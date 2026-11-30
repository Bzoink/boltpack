/*
 * boltpack-recover -- recover what can be saved from damaged BoltPack
 * archives.  "analyze" is a read-only report; "extract" writes the entries
 * that can be recovered whole.
 *
 * Exit status: 0 everything found and verified, 1 something found but the
 * set is damaged or incomplete, 2 no entry found, 3 usage or I/O error.
 */
#include "bpr.h"
#include "bpr_sc.h"

#include <stdlib.h>
#include <string.h>
#ifdef BPR_ENCRYPTION
#include <errno.h>
#include <fcntl.h>
#include <time.h>
#include <sys/stat.h>
#ifndef _WIN32
#include <unistd.h>
#endif
#endif
#include "../../frontend/common/enc_cli.h"

void bpr_unknown_option(const char *arg)
{
    char label[80];
    fprintf(stderr, "boltpack-recover: unknown option '%s'\n",
            cli_option_label(arg, label, sizeof label));
}

static void usage(FILE *o)
{
    fputs("Usage: boltpack-recover analyze [options] VOLUME...\n"
          "       boltpack-recover extract [options] -o DIR VOLUME...\n"
          "       boltpack-recover rebuild [options] -o OUT.bolt [--volume-size N] VOLUME...\n"
          "       boltpack-recover protect [options] -r PERCENT [-o SET.bpr] VOLUME...\n"
          "       boltpack-recover check [options] SET.bpr [VOLUME...]\n"
          "       boltpack-recover repair [options] -o DIR SET.bpr VOLUME...\n"
          "\n"
#ifdef BPR_ENCRYPTION
          "analyze reads damaged BoltPack archives or volume sets and reports what\n"
          "is found, without changing anything.\n"
          "Format 8 analyze reports frame CRCs without a secret. With a secret it\n"
          "reports entries. Format 8 extract and rebuild require the secret.\n"
#else
          "analyze reports damage in format 7 archives and volume sets.\n"
#endif
          "\n"
          "extract also writes the entries that can be recovered whole into DIR,\n"
          "which must not exist or must be empty.  Files are written under their\n"
          "real names only if every block decoded and the payload checksum matched;\n"
          "otherwise they are kept as NAME.damaged.  An entry with lost blocks is\n"
          "written as NAME.damaged, full length, with the lost bytes zero-filled;\n"
          "the report lists which byte ranges are ok and which are lost.\n"
          "\n"
          "rebuild writes a new, valid archive (a volume set if --volume-size is\n"
          "given) from the entries that verified, including resource-fork and\n"
          "metadata entries, which extract cannot restore. Format 7 blocks are copied\n"
          "unless a volume boundary splits one.\n"
#ifdef BPR_ENCRYPTION
          "Format 8 entries are sealed anew.\n"
#endif
          "Entries that are not whole are left out. OUT must not exist.\n"
          "\n"
          "protect writes a recovery file (.bpr) with parity for an intact archive;\n"
          "check compares volumes with it and repair rebuilds damaged or missing\n"
          "volumes from it into a new directory.  See each command's --help.\n"
          "\n"
          "Options:\n"
          "  -o DIR | -o OUT      extraction directory (extract) or new archive (rebuild)\n"
          "  --volume-size N      rebuild: volumes of at most N bytes (K, M, G suffixes)\n"
          "  --format text|json   report format (default text)\n"
          "  --report FILE        write the report to FILE\n"
          "  --set-id HEX         use only volumes of this set\n"
          "  --taint-min-run N    Fluff: after a lost block, report an ok run shorter\n"
          "                       than N bytes between tainted runs as tainted (64;\n"
          "                       1 reports every run, which can mean millions)\n"
#ifdef BPR_ENCRYPTION
          "  --key-file FILE | --key-fd FD\n"
          "  --password-file FILE | --password-fd FD | --password-env VAR\n"
          "  --allow-plaintext    allow format 7 with a secret option\n"
#endif
          "  -h, --help           this help\n"
          "\n"
          "VOLUME... is every file of the set, in any order; files are identified\n"
          "by their headers, not their names.\n", o);
}

/* How well an analysis went: a trusted table first, then how many entries
 * verified from header to trailer.  Used to choose between equally well-formed
 * copies of the same volume. */
static long analysis_score(const bpr_ctx *c)
{
    long n = 0;
    size_t k;
    for (k = 0; k < c->nent; k++)
        if (c->ent[k].status == BPR_ST_OK && c->ent[k].confidence != BPR_CONF_SUSPECT)
            n++;
#ifdef BPR_ENCRYPTION
    if (c->encrypted && bpr_enc_public_intact(c)) n++;
#endif
    return n + (c->table.status == BPR_TBL_TRUSTED ? 1000000L : 0);
}

/* Two files that claim the same volume number and look equally good: analyse
 * the set with each of them and keep the copy whose entries verify.  Returns
 * the context to use (the argument, or a better one it replaced). */
static bpr_ctx *choose_ties(bpr_ctx *c, int nfiles, char **files)
{
    int n;
    for (n = 0; n < BPR_MAX_VOLUMES && n <= c->max_number; n++) {
        int k, ties = c->ntied[n];
        for (k = 1; k < ties; k++) {
            bpr_ctx *t = (bpr_ctx *)calloc(1, sizeof(*t));
            if (t == NULL) return c;
            memcpy(t->prefer, c->prefer, sizeof t->prefer);
            t->prefer[n] = k;
            t->taint_min_ok = c->taint_min_ok;
#ifdef BPR_ENCRYPTION
            t->secret = c->secret;
#endif
            t->fixed_set_id_given = c->fixed_set_id_given;
            t->fixed_set_id = c->fixed_set_id;
            if (bpr_load_files(t, nfiles, files) != 0 || t->nfiles == 0) {
                bpr_ctx_free(t);
                free(t);
                return c;
            }
            bpr_identify(t);
            if (bpr_analyze(t) == 0 && analysis_score(t) > analysis_score(c)) {
                bpr_ctx_free(c);
                free(c);
                c = t;
            } else {
                bpr_ctx_free(t);
                free(t);
            }
        }
    }
    return c;
}

#ifdef BPR_ENCRYPTION
/* The shared parser advances to the next option; this loop advances once. */
static int secret_option(int *i, int argc, char **argv)
{
    const char *arg = argv[*i];
    if (strcmp(arg, "--key-file") != 0 && strcmp(arg, "--key-fd") != 0 &&
        strcmp(arg, "--password-file") != 0 && strcmp(arg, "--password-fd") != 0 &&
        strcmp(arg, "--password-env") != 0 && strcmp(arg, "--allow-plaintext") != 0)
        return 0;
    int rc = enc_cli_take_option(i, argc, argv);
    if (rc > 0) (*i)--;
    return rc;
}

static int load_secret(bpr_ctx *c, int extract)
{
    int have = enc_load_explicit();
    if (have < 0) return -1;
    if (!c->encrypted && have && !g_enc_allow_plain) {
        fputs("boltpack-recover: format 7 input with a secret requires --allow-plaintext\n", stderr);
        return -1;
    }
    if (c->encrypted && !have && extract && bpr_enc_kdf(c) == BP_KDF_ARGON2ID)
        have = enc_prompt_secret(0) == 0;
    if (c->encrypted && have) {
        c->secret.secret = g_enc_secret;
        c->secret.secret_len = g_enc_secret_len;
    }
    return 0;
}
#endif

int bpr_main(int argc, char **argv)
{
    const char *format = "text", *report = NULL;
    char **files;
    int nfiles = 0, i, rc;
    bpr_ctx *c;
    FILE *out;
    unsigned ok = 0, found = 0;
    size_t k;
    int extract = 0, have_x = 0, rebuild = 0, have_ri = 0, intact;
    const char *outdir = NULL;
    uint64_t volume_size = 0;
    bpr_xlist xl;
    bpr_rebuild_info ri;

    if (argc < 2) { usage(stderr); return 3; }
    if (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
        usage(stdout);
        return 0;
    }
    if (strcmp(argv[1], "protect") == 0) return bpr_cmd_protect(argc, argv);
    if (strcmp(argv[1], "check") == 0) return bpr_cmd_check(argc, argv);
    if (strcmp(argv[1], "repair") == 0) return bpr_cmd_repair(argc, argv);
    if (strcmp(argv[1], "analyze") == 0) extract = 0;
    else if (strcmp(argv[1], "extract") == 0) extract = 1;
    else if (strcmp(argv[1], "rebuild") == 0) extract = rebuild = 1;
    else {
        char label[80];
        fprintf(stderr, "boltpack-recover: unknown command '%s'\n",
                cli_option_label(argv[1], label, sizeof label));
        usage(stderr);
        return 3;
    }
    files = (char **)calloc((size_t)argc, sizeof(char *));
    c = (bpr_ctx *)calloc(1, sizeof(*c));
    if (files == NULL || c == NULL) { free(files); free(c); return 3; }
    c->taint_min_ok = 64;
    for (i = 2; i < argc; i++) {
#ifdef BPR_ENCRYPTION
        int enc_opt = secret_option(&i, argc, argv);
        if (enc_opt < 0) { rc = 3; goto done; }
        if (enc_opt > 0) continue;
#endif
        if (strcmp(argv[i], "--format") == 0 && i + 1 < argc) {
            format = argv[++i];
        } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            outdir = argv[++i];
        } else if (strcmp(argv[i], "--report") == 0 && i + 1 < argc) {
            report = argv[++i];
        } else if (strcmp(argv[i], "--volume-size") == 0 && i + 1 < argc) {
            char *end;
            unsigned long long v = strtoull(argv[++i], &end, 10);
            if (end == argv[i] || v == 0) {
                fprintf(stderr, "boltpack-recover: bad --volume-size\n");
                rc = 3;
                goto done;
            }
            if (*end == 'k' || *end == 'K') { v <<= 10; end++; }
            else if (*end == 'm' || *end == 'M') { v <<= 20; end++; }
            else if (*end == 'g' || *end == 'G') { v <<= 30; end++; }
            if (*end != '\0') {
                fprintf(stderr, "boltpack-recover: bad --volume-size\n");
                rc = 3;
                goto done;
            }
            volume_size = v;
        } else if (strcmp(argv[i], "--taint-min-run") == 0 && i + 1 < argc) {
            char *end;
            unsigned long v = strtoul(argv[++i], &end, 10);
            if (*end != '\0' || v > 1000000ul) {
                fprintf(stderr, "boltpack-recover: bad --taint-min-run\n");
                rc = 3;
                goto done;
            }
            c->taint_min_ok = (unsigned)v;
        } else if (strcmp(argv[i], "--set-id") == 0 && i + 1 < argc) {
            char *end;
            c->fixed_set_id = strtoull(argv[++i], &end, 16);
            if (*end != '\0') {
                fprintf(stderr, "boltpack-recover: bad set id\n");
                rc = 3;
                goto done;
            }
            c->fixed_set_id_given = 1;
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage(stdout);
            rc = 0;
            goto done;
        } else if (argv[i][0] == '-' && argv[i][1] != '\0') {
            bpr_unknown_option(argv[i]);
            rc = 3;
            goto done;
        } else {
            files[nfiles++] = argv[i];
        }
    }
    if (nfiles == 0 || (extract && outdir == NULL) ||
        (strcmp(format, "text") != 0 && strcmp(format, "json") != 0)) {
        usage(stderr);
        rc = 3;
        goto done;
    }
    if (bpr_load_files(c, nfiles, files) != 0) { rc = 3; goto done; }
    if (c->nfiles == 0) {
        fprintf(stderr, "boltpack-recover: no readable input files\n");
        rc = 3;
        goto done;
    }
    bpr_identify(c);
#ifdef BPR_ENCRYPTION
    if (load_secret(c, extract) != 0) { rc = 3; goto done; }
#endif
    if (bpr_analyze(c) != 0) {
        fprintf(stderr, "boltpack-recover: out of memory\n");
        rc = 3;
        goto done;
    }
    c = choose_ties(c, nfiles, files);
#ifdef BPR_ENCRYPTION
    if (c->encrypted && !bpr_enc_unlocked(c) && (extract || c->secret.secret)) {
        int kdf = bpr_enc_kdf(c);
        fprintf(stderr, "boltpack-recover: %s\n", kdf < 0
                ? "no usable format 8 key header; repair the volume bytes first"
                : c->secret.secret ? "the archive rejected the key or password"
                : kdf == BP_KDF_ARGON2ID
                ? "the archive requires a password (--password-file, --password-fd or --password-env)"
                : "the archive requires a key (--key-file or --key-fd)");
        rc = 3;
        goto done;
    }
#endif
    if (rebuild) {
        if (bpr_plan(c, &xl, 1) != 0) {
            fprintf(stderr, "boltpack-recover: out of memory\n");
            rc = 3;
            goto done;
        }
        have_x = 1;
        if (bpr_rebuild(c, &xl, outdir, volume_size, &ri) != 0) {
            fprintf(stderr, "boltpack-recover: rebuild failed: %s\n",
                    ri.problem[0] ? ri.problem : "unknown error");
            rc = 3;
            goto done;
        }
        have_ri = 1;
        xl.rebuilt = &ri;
        { size_t q; for (q = 0; q < BPR_X_COUNT; q++) xl.counts[q] = 0;
          for (q = 0; q < xl.n; q++) xl.counts[xl.r[q].outcome]++; }
    } else if (extract) {
        if (bpr_fs_prepare_root(outdir) != 0) {
            fprintf(stderr, "boltpack-recover: %s exists and is not an empty "
                    "directory\n", outdir);
            rc = 3;
            goto done;
        }
        if (bpr_extract(c, outdir, &xl) != 0) {
            fprintf(stderr, "boltpack-recover: extraction failed\n");
            rc = 3;
            goto done;
        }
        have_x = 1;
    }
    out = stdout;
    if (report != NULL) {
        out = bpr_fopen_write(report);
        if (out == NULL) {
            fprintf(stderr, "boltpack-recover: cannot write %s\n", report);
            rc = 3;
            goto done;
        }
    }
    if (strcmp(format, "json") == 0) bpr_report_json(c, have_x ? &xl : NULL, out);
    else bpr_report_text(c, have_x ? &xl : NULL, out);
    if (out != stdout) fclose(out);

    for (k = 0; k < c->nent; k++) {
        found++;
        if (c->ent[k].status == BPR_ST_OK &&
            (!c->encrypted || c->ent[k].confidence != BPR_CONF_SUSPECT)) ok++;
    }
    intact = c->complete && c->table.status == BPR_TBL_TRUSTED &&
             ok == found && c->nspan == 0;
#ifdef BPR_ENCRYPTION
    if (c->encrypted)
        intact = intact && c->table.nrec == ok && c->chain_reached_table &&
                 bpr_enc_public_intact(c);
#endif
    if (have_x) {
        unsigned got = xl.counts[BPR_X_VERIFIED] + xl.counts[BPR_X_VERIFIED_TABLE] +
                       xl.counts[BPR_X_UNVERIFIED] + xl.counts[BPR_X_CREATED];
        if (got == 0 && xl.counts[BPR_X_PARTIAL] == 0) rc = 2;
        else rc = got == xl.n && intact ? 0 : 1;
#ifdef BPR_ENCRYPTION
    } else if (c->encrypted && !bpr_enc_unlocked(c)) {
        rc = bpr_enc_public_intact(c) ? 0 : 1;
    } else if (c->encrypted && intact) {
        rc = 0; /* includes an intact empty encrypted set */
#endif
    } else if (found == 0 && c->table.nrec == 0) {
        rc = 2;
    } else {
        rc = intact ? 0 : 1;
    }
done:
    if (have_ri) bpr_rebuild_info_free(&ri);
    if (have_x) bpr_xlist_free(&xl);
    bpr_ctx_free(c);
#ifdef BPR_ENCRYPTION
    enc_forget_secret();
#endif
    free(c);
    free(files);
    return rc;
}

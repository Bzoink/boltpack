# BoltPack Compression Algorithms

**Status:** Stable
**Scope:** Current codec implementations in this source tree

This document describes the algorithms that are actually implemented in the
current codebase. It intentionally covers only the kept codecs and their
current behavior. Retired prototypes, intermediate Fluff stream layouts, and
implementation-plan history are excluded.

For the on-disk archive format, see [specification-2.0.md](specification-2.0.md).

## 1. Methods at a Glance

| Method | Name | Implementation | Primary role |
| --- | --- | --- | --- |
| 0 | Stored | `src/core/archiver.c` | Fallback for incompressible data |
| 1 | BoltLite | `src/core/boltlite.c` | Small-memory LZ77, especially for mini builds |
| 2 | boltlz | `src/core/compress.c` wrapper | Fast general-purpose compression |
| 3 | Fluff | `src/core/fluff.c` | Highest-ratio codec in the full build |
| 4 | retired | — | Former zstd method; readers reject it |

The full archiver can read and write methods 0–3. Constrained frontends
(DOS 16-bit, Win16, Amiga, Atari, Classic Mac 68 K) may
reject methods they do not ship and return `BP_ERR_UNSUPPORTED_METHOD`.

## 2. Method 0: Stored

Stored mode copies bytes verbatim into the archive and copies them back out at
extract time.

Compression behavior:

1. Write the input bytes unchanged.
1. Set `compressed_size == original_size`.
1. Skip codec-specific working memory.

Decompression behavior:

1. Verify that the stored byte count matches the expected output size.
1. Copy the payload directly.

BoltPack's archive layer uses a 99% threshold when evaluating compressed
blocks. If a codec saves less than 1%, the block is stored uncompressed
instead.

## 3. Method 1: BoltLite

### 3.1 Overview

BoltPack method 1 is an Okumura-style BoltLite codec implemented in
`src/core/boltlite.c` and declared in `src/core/boltlite.h`.

Its defining traits are:

1. A 4096-byte history window and a three-byte hash-chain matcher.
1. A one-byte token for short-distance matches and repeated distances, with
   two-byte explicit-distance tokens for other matches.
1. Match lengths from 3 through 66 bytes; long runs can be encoded using the
   preceding match distance.
1. One flag byte per 8 symbols, with bit 0 describing the first symbol.
1. An 18,432-byte fixed encoder workspace. The decoder needs no workspace.
1. Native 16-bit positions and lengths on 16-bit mini targets, whose block
   size is capped at 32 KiB.

Select BoltLite with `-1` / `--boltlite`. It has two encoder levels that write
the same bitstream, so any reader decodes either:

1. **Level 1 (default).** The fast encoder: a lazy hash-chain parser that needs
   an 18,432-byte workspace. The mini builds (including every 16-bit build) have
   only this level.
1. **Level 2 (`-l 2`, `--best`).** An optimal parse (`boltlite_compress_opt`):
   a dynamic program over positions, with the previous match distance as state
   because the repeat-distance token depends on it, run on 8,192-byte segments
   (matches may reach back into earlier segments but not past the end of a
   segment). It costs bits exactly (a literal or a one-byte token 9 bits, an
   explicit token 17), prunes states more than 30 bits worse than the best, tries
   up to 128 hash-chain candidates per position, and needs about 2.4 MB of work
   memory. On 32 KiB blocks it is 3-4% smaller than level 1 on text and desktop
   data and 0.5-1% smaller on 6502 and Z80 machine code, and about 13 times
   slower (roughly 0.85 MB/s against 11 MB/s on a 2020 desktop CPU).

### 3.2 Format-Fixed Parameters

| Parameter | Value | Meaning |
| --- | --- | --- |
| History window | 4096 | Maximum back-distance |
| Maximum match length | 66 | Explicit matches cap at 10; repeats can reach 66 |
| Minimum match length | 3 | Shorter runs become literals |
| Flag packing | 8 bits | Bit 0 is the first symbol in each flag byte |
| Work buffer | 18432 | 1024 bucket heads plus two 4096-slot links |

The token layout is:

```text
flag bit = 1 -> literal byte follows
flag bit = 0 -> match token follows

00xxxxxx      -> distance 1..8 and length 3..10, in one byte
01xxxxxx      -> previous match distance and length 3..66, in one byte
1xxxxxxx yyyyyyyy -> explicit distance 1..4096 and length 3..10
```

### 3.3 Current Compressor Behavior

The encoder hashes each three-byte prefix into 1024 buckets, with a bounded
chain search (64 candidates) and a small lazy check. A circular 4096-slot
index is maintained in insertion order; expiring the oldest position unlinks
it from its bucket in constant time. This replaces the old binary-search-tree
workspace and reduces scratch from 29,200 to 18,432 bytes.

The 16-bit mini build caps input blocks at 32 KiB. Under the 16-bit compiler
configuration, matcher positions, lengths, and distances use native
`unsigned int`, avoiding 32-bit arithmetic in the hot search loop. Hash heads
and links remain 16-bit values because a slot index is at most 4095.

### 3.4 Current Decompressor Behavior

The decoder reads each flag byte and token directly from the stream. Match
tokens use back-distances into already produced output, so overlapping runs
are copied forward in place. It stops after producing exactly `dst_len` bytes,
requires the input stream to end at that boundary, and allocates no scratch.

### 3.5 Bounds and Memory

The current documented bound matches the implementation:

```text
worst_case = src_len + src_len / 8 + 16
```

The public API requires `BOLTLITE_WORK_SIZE` bytes for compression; the decoder's
work argument is ignored and may be null. Format 7, encrypted format 8 and
Micro use the same compact BoltLite bitstream. See the [format overview](format.md)
for opening retired archive versions.

## 4. Method 2: BoltLZ

Method 2 uses the C89 implementation in `src/core/boltlz.c`, with archive
wrappers in `src/core/compress.c`. It supports two encoder levels: level 1
(Fast) and level 2 (Balanced, the default). The CLI accepts only `-l 1` and
`-l 2`; other numeric levels are rejected. `--light` selects Fast, while
`--standard` and `--best` both select Balanced. Both modes use the same
format-2 block decoder and a maximum 256 KiB block.

Fast searches one hash candidate with adaptive skipping. Balanced searches
two candidates plus the previous distance and uses bounded lazy matching.
Both extend matches backwards through pending literals. The byte-oriented
stream has combined literal/match tokens, canonical ULEB128 extensions,
and a repeated-distance bit. The [normative specification](specification-2.0.md)
defines the complete representation.

The core codec allocates no memory. The archive writer caches a 64 KiB
workspace that supports both modes, avoiding per-block allocation. Fast
needs 32 KiB workspace when used independently. Blocks up to 64 KiB use
packed 16-bit entries internally; larger blocks use 32-bit entries. The
public workspace sizes remain the worst case. Decompression needs no
workspace beyond the declared input and output buffers, and accepts
unaligned buffers without requiring padding.

Each block is compressed independently. The archive stores blocks verbatim
when compression saves less than 1%. Input capacity and exact output length
are checked, and archives carry file and block CRC-32 checksums. All
GCC/Clang codec builds use `-O2`.

OpenMP-enabled Linux and Windows CLI builds can compress independent BoltLZ
blocks in parallel for sufficiently large files. The writer buffers a bounded
batch, gives each worker its own workspace, and writes completed blocks in
archive order, so the stream format and decoder remain unchanged. Small files
stay sequential; `-j N` limits workers and `--single-thread` disables the
parallel path. Other builds use sequential compression.

16-bit mini builds include the same decoder through the decoder-only build
path and accept blocks within their existing 32 KiB memory limit. They
continue to create Stored or BoltLite archives. Other mini builds support
BoltLZ Balanced compression.

## 5. Method 3: Fluff

### 5.1 Overview

Fluff is BoltPack's ratio-oriented codec. The current implementation is in
`src/core/fluff.c` and `src/core/fluff.h`.

The current implementation combines:

1. A 256 KB LZ77 window.
1. A hybrid hash-chain match finder (levels 3-9) or, at levels 1 and 2, a
   fast candidate-list matcher.
1. A three-entry repeat-distance ring.
1. A rep-aware greedy parser with lazy lookahead (the fast parser of levels
   1 and 2 and the optimal parser of level 9 are described below).
1. FSE/tANS entropy coding (current normal blocks use stream version `0x09`;
   grouped reset blocks use `0x89`).

The encoder writes the compact `0x09` block format. The decoder also accepts
the earlier `0x07`/`0x87` and `0x08`/`0x88` FSE/tANS blocks and the original adaptive range coder
format (stream version `0x06`) for backward compatibility with archives written
by previous releases.

**Stream version `0x08` (compact FSE)** differs from `0x07` only in the block
header — the LZ77 token streams are unchanged:

- **Count tables** are stored with a varint + zero-run code instead of a raw
  `289×u16` + `48×u16` dump (saves several hundred bytes per block; the win is
  proportionally largest on small blocks and many-small-file archives).
- **Header scalar fields** shrink: the two FSE initial states become `u16`
  (state `< 1024`) and the two stream lengths become `u24` (block `≤ 256 KB`),
  saving 6 bytes per block.

Rep-match lengths keep the `0x07` flat 5-bit raw index. (Entropy-coding them
through the litlen FSE table was evaluated and measured net-negative on every
corpus file, so it was not adopted.)

BoltPack 1.8 introduced the current encoder layout, `0x09`/`0x89`, using the
same headers, alphabets, and table sizes with a shifted ANS state interval.
The parser is unchanged. Earlier BoltPack versions reject these streams; the
current decoder retains the older layouts. See [the experiment results](fluff-experiments-2026-10-15.md)
and [state-transition equations](specification-2.0.md#346b-versions-0x09-and-0x89-shifted-state-fse).

### 5.2 Format-Fixed Parameters

| Parameter | Value | Notes |
| --- | --- | --- |
| Stream version | `0x09` / `0x89` | Current shifted-state FSE; reads legacy `0x07`/`0x87`, `0x08`/`0x88`, and `0x06` |
| Window bits | 18 | 256 KB window |
| Window size | 262144 | `1 << 18` |
| Minimum match | 3 | Shared by normal and repeat matches |
| Maximum match | 258 | DEFLATE-style upper bound |
| Main hash table | 131072 | 17-bit 4-byte hash |
| Sub-hash table | 65536 | 3-byte recent-position table |
| Default chain depth | 256 | Tuned by compression level (levels 3-9: 32, 64, 96, 128, 192, 256, 512) |
| Good-match early stop | 64 | Stop deeper chain search at large matches |
| Lit/len alphabet | 289 | Literals, EOB, match lengths, rep-match symbols |
| Distance alphabet | 48 | Format-defined distance categories |
| Repeat-distance symbols | 286-288 | Reuse `rep0`, `rep1`, `rep2` |

### 5.2a Modern Fast-Fluff Path

Modern OpenMP-enabled builds may also use `src/core/fluff_fast.c` as an
alternate encoder for method `3`. It keeps Fluff's on-disk format compatible
with the strict-C89 decoder, but compresses blocks in parallel and groups
consecutive blocks into shared-history batches (default group size `2`) so the
ratio loss from resetting history stays bounded.

When preceding history is available, groups preload it and preserve the normal
`0x09` stream version. A cold group's first compressed block uses `0x89`,
which resets decoder history. Later blocks use the ordinary `0x09` header and can still refer back to the
earlier blocks in that batch.

### 5.3 Current Encoder Pipeline

The current Fluff encoder is best understood as the following concrete stages.

1. **Persistent context and cross-block history.**
   `fluff_ctx_t` keeps the ring buffer, hash tables, and file position across
   blocks in the same file so later blocks can refer back to earlier ones.
1. **Hybrid match finding.**
   `fl_find_match_hyb()` searches a 4-byte hash chain and also probes a dense
   3-byte sub-hash table. The sub-hash does not replace the main chain; it
   seeds the rejection threshold so the chain search starts from a stronger
   minimum match length.
1. **Fast parser (levels 1 and 2).**
   `fl_parse_fast()` replaces the chain search with a short candidate list: a
   4-byte hash bucket (one entry at level 1, two at level 2), a second hash
   over 8 bytes that finds long matches a crowded bucket has pushed out, and
   the three repeat distances. Misses advance faster the longer they run, so
   incompressible data is skipped quickly; pending literals are flushed when a
   match is found and the match is extended backwards over them. Level 2 looks
   one position ahead and takes the later match when its estimated savings are
   more than 8 bits better. The minimum match is 5 at level 1 and 4 at level 2.
   The tokens are the chain parser's, so the entropy coder and the decoder are
   unchanged, and the output is the same on every host (the hashes load bytes
   explicitly little-endian). Measured on five Silesia files (dickens, samba,
   xml, osdb, ooffice; 61 MB, one thread, 256 KiB blocks):

   | Level | Size | Encode speed |
   | ---: | ---: | ---: |
   | 1 | 30.9% | 54 MB/s |
   | 2 | 29.6% | 37 MB/s |
   | 3 | 28.7% | 17 MB/s |
   | 8 | 28.3% | 8.6 MB/s |

   Before the fast parser, level 1 was 29.5% at 27 MB/s and level 2 was 29.1%
   at 22 MB/s. Highly repetitive data (nci, xml) gives up more than text does.
1. **Optimal parser (level 9, fast-Fluff builds).**
   `fl_parse_optimal()` replaces the greedy/lazy parser with a shortest-path
   search over a window of up to 4096 positions. Each position is a node that
   stores the cheapest known cost (in 1/16 bit) of reaching it, the token that
   arrived there and the repeat ring (`rep0`-`rep2`) on that path. From each
   node it tries a literal, the three repeat distances and every
   (length, distance) pair that `fl_opt_collect()` finds (the 3-byte
   candidate, then each strictly longer hit on the 4-byte chain, nearest
   first, 64 probes). When nothing beyond the current node is reachable, the
   window is full, or a match of 128 bytes or more appears, the cheapest path
   is traced back and emitted through the ordinary token emitters, so the
   entropy coder and decoder are unchanged. Prices are `log2(L) - log2(count)`
   from the previous block's normalized FSE tables (a static prior for the
   first block of a file or parallel group), blended with the current block's
   counts every 16 KiB. A repeat match costs its symbol plus five raw bits plus
   the length extra bits; a normal match costs both symbols plus extra bits.
   Only integer arithmetic is used, so the output is identical on every host.
   Enabled by `BOLTPACK_FAST_FLUFF` or `-DFLUFF_OPTIMAL`, excluded by
   `-DFLUFF_NO_OPTIMAL`. Measured on the Silesia corpus at 256 KiB blocks,
   one thread: 59,990,583 bytes against 62,350,401 for the greedy parser
   (-3.8%), at about twice the encode time. The workspace is about 150 KB per
   context, allocated on first use.
1. **Distance-aware short-match filtering.**
   The encoder rejects matches that expand the stream: `len <= 3` at
   `dist > 512`, and `len <= 4` at `dist > 49152`.
1. **Repeat-distance scoring.**
   `fl_apply_rep_ring()` tests `rep0`, `rep1`, and `rep2` against the current
   normal match. `fl_match_savings_est()` compares the estimated bit cost of a
   normal match against the cheaper rep-token form.
1. **Rep-aware greedy parsing with lazy lookahead.**
   `fl_parse_greedy()` evaluates the current position, then checks `i + 1`. If
   the lazy candidate wins by more than 8 bits, it may also evaluate `i + 2`
   before committing. This is the current kept parser. Discarded parser
   experiments and profiling-only heuristics are not part of the shipped
   algorithm.
1. **Distance-symbol lookup.**
   At every level, a direct table covers distances through 512 bytes and
   128-position buckets cover longer distances. The encoder derives both
   tables from the existing symbol bases during initialization, using 2.5 KiB
   of shared storage. Pricing and emission use the same symbols, extra-bit
   widths and values as the previous scan. Level 9 retains its optimal parser
   and four-byte match key. The emitted bitstream is unchanged.
1. **FSE/tANS emission.**
   After tokenization, the encoder normalizes lit/len and distance symbol
   frequencies to power-of-two table sizes (`L = 1024` for lit/len,
   `L = 512` for distance). It writes the compact count tables, reserves the
   states and stream lengths, then encodes tokens backwards through the ANS
   state machine. The literal/length stream goes directly into the output;
   the distance/raw stream reuses consumed token storage and is appended
   afterwards. Internal tokens end with their type, eliminating a separate
   index for backwards traversal.

### 5.4 Current Decoder Pipeline

`fluff_decompress_block_ctx()` dispatches on the stream version byte:

**Version `0x89` (shifted-state FSE/tANS reset block) — grouped fast-fluff format:**

1. Validate the four-byte `F`, `L`, `0x89`, `18` stream header.
1. Reset the Fluff history window and repeat-distance state for the current
   context.
1. Decode the remainder of the block exactly as version `0x09`.

**Version `0x09` (compact shifted-state FSE/tANS) — current format:**

1. Validate the four-byte `F`, `L`, `0x09`, `18` stream header.
1. Parse the compact count-table header and scalar fields as described in
   the format specification, then locate the FSE and raw extra-bit streams.
1. Build shifted-state FSE decode tables from the decoded count tables.
1. Initialize ANS states from the compact header.
1. Decode tokens forwards by advancing through the ANS decode table and reading
   backwards from the pre-written bitstreams.
1. For each token: emit literal, or compute match length + distance (or
   reuse a rep distance), then copy via overlap-safe LZ77.
1. Bulk-copy the finished block into the ring buffer so the next block can use
   cross-block references.

**Versions `0x08`/`0x88` (compact FSE/tANS) — legacy read-only:**

Use the same compact header and token alphabets with the earlier ANS state
mapping. Version `0x88` resets history before decoding.

**Versions `0x07`/`0x87` (legacy FSE/tANS) — legacy read-only:**

1. Validate the four-byte `F`, `L`, `0x07` or `0x87`, `18` stream header.
1. Read the fixed-size count tables, states, lengths, and FSE/raw streams.
1. Build the FSE tables and decode the tokens as for `0x08`.
1. Version `0x87` first resets the Fluff history window and repeat-distance state.

**Version `0x06` (range coder) — legacy read-only:**

1. Validate the four-byte `F`, `L`, `0x06`, `18` stream header.
1. Initialize adaptive probability tables for the 9-bit lit/len binary tree
   (512 nodes) and the 6-bit distance binary tree (64 nodes) at 50/50 (`p = 2048`).
1. Decode tokens from a single continuous bitstream, updating probabilities
   after each decoded bit.
1. Perform overlap-safe LZ77 copy for all back-references.
1. Bulk-copy the finished block into the ring buffer.

### 5.5 Stored-Fallback Synchronization

One implementation detail matters for correctness: when the archive layer tests
Fluff for a block and then stores that block uncompressed because it misses the
99% threshold, the decompressor still has to advance the Fluff history window.

That is why the current code includes `fluff_ctx_feed_raw()`: it keeps the
Decoder's ring buffer synchronized with stored fallback blocks inside an
otherwise Fluff-compressed file.

### 5.6 Repeat-Distance Ring State

Fluff updates its three-entry repeat-distance ring after every emitted or
decoded match, including repeat-distance matches.

The update rule is move-to-front rather than simple append:

1. Reusing `rep0` leaves the ring unchanged.
1. Reusing `rep1` promotes it to `rep0` and demotes the old `rep0` to `rep1`.
1. Reusing `rep2` promotes it to `rep0`, shifts the old `rep0` to `rep1`, and
   shifts the old `rep1` to `rep2`.
1. A new distance not already in the ring becomes `rep0`, and the previous
   `rep0` and `rep1` slide down to `rep1` and `rep2`.

This is the behavior implemented by `fl_update_rep_ring()` and is shared by the
encoder and decoder. The repeat-distance tokens (286-288) therefore do more
than shorten the token stream: they also refresh the reused distance for future
matches.

### 5.7 Indicative Current Performance

At 256 KB blocks, the kept current implementation is roughly in this range on a
modern x86-64 Linux system:

| Corpus  | Ratio  | Compress  | Decompress |
| ------- | ------ | --------- | ---------- |
| Silesia | 29.45% | 15.2 MB/s | 466.9 MB/s |
| Curated | 28.35% | 15.7 MB/s | 438.3 MB/s |

On the whole Silesia corpus (211,938,580 bytes) with the CLI, 256 KB blocks
and one thread, the default level 8 produces 62,463,043 bytes (29.47%, about
8 MB/s) and level 9 with the optimal parser 59,990,583 bytes (28.31%, about
3 MB/s); before the optimal parser level 9 produced 62,350,401 bytes (29.42%,
about 6 MB/s). With the automatic threads on a 12-thread machine the compress
times were 7.2 s (level 8) and 14.2 s (level 9).

These numbers describe the current reference implementation. They are useful
for orientation, not as a wire-format guarantee. Fast-fluff modern builds trade
a small amount of ratio for much higher compression throughput, but they still
write method `3` archives rather than introducing a separate archive method.

## 6. Method 4 (retired)

Method 4 was Zstandard (zstd). It has been removed. Readers reject method 4
with `BP_ERR_UNSUPPORTED_METHOD`; no zstd encoder or decoder is built.

## 7. Memory Profile

| Method | Compression-side working memory | Decompression-side working memory |
| --- | --- | --- |
| 0 | No codec scratch beyond the caller’s buffers | No codec scratch beyond the caller’s buffers |
| 1 | 18,432-byte hash-chain workspace | No decoder scratch |
| 2 | 32 KiB Fast / 64 KiB Balanced heap workspace | No codec workspace |
| 3 | About 2.52 MiB internally at 256 KiB blocks, per encoder | About 276 KiB context plus 5.4 KiB temporary table scratch |

Fluff's encoder total includes its context, match tables and reusable scratch;
it excludes caller buffers, allocator overhead and stack. The
[allocation investigation](fluff-memory-2026-10-15.md) gives exact requested
bytes and growth peaks. Its 256 KiB history supports cross-block matches.

## 8. Validation

The current implementations are covered by the repository test suite in `test/`.
Relevant checks include:

1. `test/check_boltpack.py` for end-to-end archive behavior.
1. `make unit-test` for the C unit suites in `test/unit/`.

### Fluff development checks

[`test/unit/test_fluff.c`](../test/unit/test_fluff.c) covers direct codec
round trips, levels, bounds, history, legacy streams, allocator ownership,
and allocation failures. Run `make unit-test` and `make unit-test-asan` for
normal and sanitizer checks. Threaded archive behavior needs separate CLI
integration checks with an OpenMP-enabled build and explicit thread/group
settings.

[`test/bench_fluff.py`](../test/bench_fluff.py) builds isolated baseline and
candidate sources and runs alternating, verified codec measurements. It
retains source, executable and corpus hashes, compiler flags, raw samples,
and summaries. Portable and modern SIMD runs are separate; `--modern` still
uses sequential encoding and does not measure threaded archive throughput.
Allocation, filesystem I/O and archive metadata are outside the timed codec
loops. Compare per-file results as well as aggregate size and time.

For encoder changes, verify candidate streams with a frozen compatible
decoder and baseline streams with the candidate decoder. Cover mixed
compressed/stored blocks, persistent history, cold and warm parallel groups,
reset markers, malformed input, and long-stream position boundaries before
making wider compatibility claims. Cross-builds alone do not establish
runtime correctness or speed.

`make parse-dump` produces a parser CSV. Detailed search counters require
`FLUFF_STATS`; the `*_ctx_trace` wrappers currently ignore their trace
argument. Neither interface is a complete encoded-bit accounting tool.
There is no dedicated Fluff libFuzzer target; the generic `make fuzz` recipe
references an absent script. The working BoltLZ fuzzer does not exercise
Fluff.

The dated reports in the [documentation index](README.md) describe their
measured revisions.

## 9. References

1. Haruhiko Okumura, original LZSS design and binary-search-tree matcher.
1. J. Duda, “Asymmetric numeral systems,” arXiv:0902.0271, 2009 — theoretical
   basis for the FSE/tANS entropy coder in Fluff.
1. [specification-2.0.md](specification-2.0.md) for the exact BoltPack wire
   format.

/* Run the DOS CLI once per line of test arguments and record its output and status. */
#include <fcntl.h>
#include <process.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#ifdef __WATCOMC__
#include <io.h>
typedef const char *guest_arg_t;
#else
typedef char *guest_arg_t;
#endif

int main(void)
{
    FILE *input = fopen("COMMANDS.TXT", "r");
    FILE *results = fopen("RESULT.TXT", "w");
    char executable[] = "BOLTPACK.EXE";
    char line[256], log_name[16];
    unsigned index = 0;

    if (!input || !results || !freopen("NUL", "r", stdin)) return 2;
    while (fgets(line, sizeof line, input)) {
        guest_arg_t args[24];
        char *token;
        unsigned count = 1;
        int log, rc;

        if (!strchr(line, '\n')) return 2;
        args[0] = executable;
        for (token = strtok(line, " \t\r\n"); token;
             token = strtok(NULL, " \t\r\n")) {
            if (count + 1 >= sizeof args / sizeof args[0]) return 2;
            args[count++] = token;
        }
        args[count] = NULL;
        sprintf(log_name, "LOG%02u.TXT", index++);
        log = open(log_name, O_WRONLY | O_CREAT | O_TRUNC | O_BINARY, 0600);
        if (log < 0 || dup2(log, 1) < 0 || dup2(log, 2) < 0) return 2;
        close(log);
        rc = spawnv(P_WAIT, executable, args);
        fprintf(results, "%d\n", rc);
        if (fflush(results) != 0) return 2;
    }
    if (ferror(input) || fclose(results) != 0) return 2;
    fclose(input);
    results = fopen("FINISH.TXT", "w");
    return !results || fclose(results) != 0 ? 2 : 0;
}

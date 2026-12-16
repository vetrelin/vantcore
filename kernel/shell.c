#include "vfs.h"
#include "tasks.h"
#include "console.h"
#include "trap.h"
#include "fetch.h"

static int equal(const char *a, const char *b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

void shell(unsigned long hart)
{
    char line[PATH_MAX_V];
    unsigned n = 0;
    int cr = 0, overflow = 0;
    print("Type help for commands.\nvantcore> ");
    for (;;) {
        int c = console_read();
        if (c < 0) {
            __asm__ volatile ("wfi");
            continue;
        }
        int skip = cr && c == '\n';
        cr = c == '\r';
        if (skip) continue;
        if (cr || c == '\n') {
            print("\n");
            while (n && line[n-1] == ' ') --n;
            line[n] = 0;
            if (overflow) print("Line too long; command ignored.\n");
            else if (equal(line, "fetch")) fetch(hart);
            else if (equal(line, "demo")) {
                print(tasks_run(0) ? "Both tasks exited\n" : "Task test failed\n");
            }
            else if (equal(line, "help")) print(
                "ls [path]  pwd  cd [path]  mkdir path  touch path  cat path\n"
                "write path text   Replace a file with a line\n"
                "append path text  Add a line to a file\n"
                "cp src dst        Copy to a new file\n"
                "rm path           Remove a file\n"
                "rmdir path        Remove an empty directory\n"
                "stat path         Show type, owner, mode and Unix timestamps\n"
                "chmod mode path   Set octal permissions\n"
                "chown uid gid path   Set owner and group\n"
                "mv src dst        Move to an unused path\n"
                "ln -s target path    Create a symbolic link\n"
                "readlink path     Print a link target\n"
                "id                Show numeric UID and GID\n"
                "as uid gid cmd    Test one file command (except cd)\n"
                "cache [on|off|clear]   Read cache statistics or reset\n"
                "bench path   Read first 64 KiB 16 times\n"
                "mounts List mounted volumes\n"
                "df     Current volume usage\n"
                "demo   Run two user tasks\nfetch  System information\n"
                "clear  Clear screen\nhelp   List commands\n");
            else if (equal(line, "clear")) print("\033[2J\033[H");
            else if (n && !vfs_command(line)) print("Unknown command. Type help.\n");
            overflow = 0;
            n = 0;
            print("vantcore> ");
        } else if (c == 8 || c == 127) {
            if (n) { --n; print("\b \b"); }
        } else if (c >= 32 && c <= 126 && (n || c != ' ')) {
            if (n == sizeof line - 1) { overflow = 1; continue; }
            line[n++] = c;
            console_putc(c);
        }
    }
}

#pragma once
// Vantcore ABI: a7 = operation, a0..a2 = arguments, a0 = signed result.
enum { SYS_OPEN = 1024, SYS_COMMIT = 1025, SYS_CLOSE = 57, SYS_READ = 63, SYS_WRITE = 64, SYS_EXIT = 93 };
enum { OPEN_WRITE = 1, OPEN_CREATE = 2, OPEN_TRUNC = 4, OPEN_EXCL = 8, OPEN_STAGED = 16,
       OPEN_MASK = OPEN_WRITE | OPEN_CREATE | OPEN_TRUNC | OPEN_EXCL | OPEN_STAGED };
enum { NO_DISK = -1, NOT_FOUND = -2, BAD_PATH = -3, NOT_DIR = -4,
       IS_DIR = -5, EXISTS = -6, FULL = -7, IO_ERROR = -8, BAD_FD = -9, BUSY = -10, READ_ONLY = -11,
       DENIED = -12, LINK_LOOP = -13, NOT_LINK = -14, CROSS_VOLUME = -15 };

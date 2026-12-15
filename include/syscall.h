#pragma once
// Vantcore ABI: a7 = operation, a0..a2 = arguments, a0 = signed result.
enum { SYS_OPEN = 1024, SYS_CLOSE = 57, SYS_READ = 63, SYS_WRITE = 64, SYS_EXIT = 93 };
enum { OPEN_WRITE = 1, OPEN_CREATE = 2, OPEN_TRUNC = 4, OPEN_EXCL = 8 };

#pragma once
#define SECTOR 512
struct block {
    unsigned long sectors;
    int (*read)(unsigned long sector, void *data);
    int (*write)(unsigned long sector, const void *data);
    int (*flush)(void);
};
const struct block *board_disk(void);

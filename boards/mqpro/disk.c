#include "block.h"

// D1 MMC support is not available yet. Keep the diagnostic shell usable.
const struct block *board_disk(void) { return 0; }

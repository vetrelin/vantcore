#pragma once
#define PAGE_SIZE 4096UL
int memory_init(const unsigned char *dt);
unsigned long ram_size(void);
unsigned long free_pages(void);
unsigned long used_pages(void);
unsigned long peak_pages(void);
unsigned long stack_watermark(void);
void *page_alloc(void);
int page_free(void *page);

unsigned long pool_end(void);
int sv39_init(void);

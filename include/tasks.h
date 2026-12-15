#pragma once
#define USER_CODE 0x400000UL
#define USER_STACK 0x402000UL
#define USER_TOP (USER_STACK + 4096UL)
int tasks_run(int fault_test);
void user_stack(void *page);
int copy_task(const char *src, const char *dst);

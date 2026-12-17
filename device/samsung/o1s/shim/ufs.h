#pragma once
#include <stdint.h>
void test_ufs(void);
/* Persistent progress marker in the BOOT partition tail (see ufs.c). */
uint32_t ufs_mark(uint32_t code);

#pragma once
#include <stdint.h>
void test_ufs(void);
/* Persistent progress marker in the BOOT partition tail (see ufs.c). */
uint32_t ufs_mark(uint32_t code);
/* Same marker with four extra u32 values (probe results). */
uint32_t ufs_mark4(uint32_t code, uint32_t v0, uint32_t v1, uint32_t v2, uint32_t v3);

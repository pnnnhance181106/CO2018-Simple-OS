/*
 * Copyright (C) 2026 pdnguyen of HCMC University of Technology VNU-HCM
 *
 * demacOprx release
 * Source Code License Grant: The authors hereby grant to Licensee
 * personal permission to use and modify the Licensed Source Code
 * for the sole purpose of studying while attending the course CO2018.
 *
 * system bus - Only for dma_testbech simulation access
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdatomic.h>
#include "sysbus.h"

// Maximum number of memory banks supported
#define MAX_MEMORY_BANKS 8

// Memory bank structure
typedef struct {
    uint8_t* data;
    size_t size;
    int initialized;
} memory_bank_t_struct;

// Array of memory banks
static memory_bank_t_struct g_banks[MAX_MEMORY_BANKS] = {0};
static int g_bank_count = 0;
/* Physical RAM attached from Simple OS */
static uint8_t *g_os_ram = NULL;
static size_t g_os_ram_size = 0;
static atomic_uint_fast64_t g_dma_done_events = ATOMIC_VAR_INIT(0);

/* Attach Simple OS physical RAM to DMA system bus */
int sysbus_attach_ram(void *storage, size_t size_bytes)
{
    if (storage == NULL || size_bytes == 0)
        return -1;

    g_os_ram = (uint8_t *)storage;
    g_os_ram_size = size_bytes;

    return 0;
}

/* Detach RAM without releasing Memory module's storage */
void sysbus_detach_ram(void)
{
    g_os_ram = NULL;
    g_os_ram_size = 0;
}
// Initialize a memory bank with given size in bytes
memory_bank_t memory_bank_init(size_t size_bytes) {
    // Find first free slot
    int free_slot = -1;
    for (int i = 0; i < MAX_MEMORY_BANKS; i++) {
        if (!g_banks[i].initialized) {
            free_slot = i;
            break;
        }
    }

    if (free_slot == -1) {
        printf("Maximum number of memory banks (%d) reached\n", MAX_MEMORY_BANKS);
        return MEMORY_BANK_INVALID;
    }

    if (size_bytes == 0) {
        printf("Invalid bank size: 0\n");
        return MEMORY_BANK_INVALID;
    }

    uint8_t* data = (uint8_t*)malloc(size_bytes);
    if (!data) {
        printf("Failed to allocate memory bank of %zu bytes\n", size_bytes);
        return MEMORY_BANK_INVALID;
    }

    memset(data, 0, size_bytes);
    g_banks[free_slot].data = data;
    g_banks[free_slot].size = size_bytes;
    g_banks[free_slot].initialized = 1;
    g_bank_count++;

    printf("Memory bank [%d] initialized: %zu bytes at address %p\n", free_slot, size_bytes, (void*)data);
    return free_slot;
}

// Cleanup memory bank
void memory_bank_cleanup(void) {
    for (int i = 0; i < MAX_MEMORY_BANKS; i++) {
        if (g_banks[i].initialized) {
            if (g_banks[i].data) {
                free(g_banks[i].data);
                g_banks[i].data = NULL;
            }
            g_banks[i].size = 0;
            g_banks[i].initialized = 0;
            g_bank_count--;
            printf("Memory bank [%d] cleaned up\n", i);
        }
    }
}

int memory_bank_is_available(void) {
    // Check if at least one memory bank is initialized
    for (int i = 0; i < MAX_MEMORY_BANKS; i++) {
        if (g_banks[i].initialized) {
            return 1;
        }
    }
    return 0;
}

// Get pointer to locate data at offset

void* memory_bank_get_ptr(uint64_t offset) {

    /* Simple OS: access physical RAM */
    if (g_os_ram != NULL) {
        if (offset >= g_os_ram_size)
            return NULL;

        return g_os_ram + (size_t)offset;
    }

    /* Original DMA testbench: access Memory Bank */
    if (!g_banks[0].initialized || g_banks[0].data == NULL ||
        offset >= g_banks[0].size)
        return NULL;

    return g_banks[0].data + (size_t)offset;
}

// Get bank size in bytes
size_t memory_bank_get_size() {
    return g_banks[0].size;
}


#ifdef __cplusplus
extern "C" {
#endif
/* Check whether a 4-byte DMA access is within memory bounds */
static int sysbus_valid_4bytes(long long offset)
{
    if (offset < 0)
        return 0;

    size_t size = 0;

    if (g_os_ram != NULL)
        size = g_os_ram_size;
    else if (g_banks[0].initialized)
        size = g_banks[0].size;

    uint64_t addr = (uint64_t)offset;

    return addr <= size && 4 <= size - addr;
}
/**
 * DPI Callback: Called from RTL when DMA read access
 */
int dpi_bank_read32_legacy(long long offset) {
    if (!sysbus_valid_4bytes(offset)) {
     fprintf(stderr, "[DMA] Invalid read address: %lld\n", offset);
    return 0;
    }
    uint8_t data[4] = {0};

    void* src = memory_bank_get_ptr((size_t)offset);

    //printf("MEM READ RESULT: Address=%p, DPI return=%x, Readback=%x, Match=%d\n",
    //        (void*)((size_t)offset), *(unsigned int*)data, *(unsigned int*)data, 1);
    //fflush(stdout);
    
    memcpy(&data, src, 4);

    return  *((uint32_t*)data);
}

/**
 * DPI Callback: Called from RTL when DMA write access
 */
int dpi_bank_write32_legacy(long long offset, int value) {
    if (!sysbus_valid_4bytes(offset)) {
    fprintf(stderr, "[DMA] Invalid write address: %lld\n", offset);
    return -1;
    }
    void* dst = memory_bank_get_ptr((size_t)offset);
    //printf("MEM WRITE RESULT: Address=%p, Write data=%x, Write rc=0, Readback=%x, Match=1\n",
    //        (void*)((size_t)offset), *(unsigned int*)&value, *(unsigned int*)&value);
    memcpy(dst,  &value, 4);
    //fflush(stdout);
       
    return 0;
}


/**
 * DPI Callback: Called from RTL when DMA transfer completes
 */
uint64_t dma_done_event_count(void)
{
    return (uint64_t)atomic_load_explicit(
        &g_dma_done_events, memory_order_acquire);
}

void dma_done_callback(void)
{
    atomic_fetch_add_explicit(
        &g_dma_done_events, 1, memory_order_release);
    printf("DMA completed\n");
    fflush(stdout);   // keep ordering vs. printf_IMPORTANT output
}

#ifdef __cplusplus
}
#endif


/*
 * tests/dma_stub.c
 *
 * Test-only replacement of dma_submit_segments(). In the real OS it is
 * defined in os.c (asynchronous request to the DMA RTL co-processor); the
 * unit tests of libmem_dma_memcpy() link this file instead and the copy is
 * done synchronously inside the simulated physical RAM.
 *
 * Linked only by `make test-mm64`.
 */
#include "dma.h"
#include "common.h"
#include <string.h>

int dma_submit_segments(struct pcb_t *caller,
                        const struct dma_segment_t *segments, size_t count)
{
  size_t i;
  uint8_t *ram;
  uint64_t ram_size;

  if (caller == NULL || caller->krnl == NULL || caller->krnl->mram == NULL ||
      caller->krnl->mram->storage == NULL || segments == NULL || count == 0)
    return -1;

  ram = (uint8_t *)caller->krnl->mram->storage;
  ram_size = (uint64_t)caller->krnl->mram->maxsz;

  for (i = 0; i < count; i++)
  {
    if (segments[i].length == 0 ||
        segments[i].source >= ram_size ||
        segments[i].destination >= ram_size ||
        segments[i].length > ram_size - segments[i].source ||
        segments[i].length > ram_size - segments[i].destination)
      return -1;
    memmove(ram + segments[i].destination, ram + segments[i].source,
            (size_t)segments[i].length);
  }
  return 0;
}

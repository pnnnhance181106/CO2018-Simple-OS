/*
 * Copyright (C) 2026 pdnguyen of HCMC University of Technology VNU-HCM
 */

/* Caitoa release
 * Source Code License Grant: The authors hereby grant to Licensee
 * personal permission to use and modify the Licensed Source Code
 * for the sole purpose of studying while attending the course CO2018.
 */

// #ifdef MM_PAGING
/*
 * PAGING based Memory Management
 * Memory physical module mm/mm-memphy.c
 */

#include "mm.h"
#include "mm64.h"
#include <limits.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef MM64
#define MEMPHY_PAGESZ PAGING64_PAGESZ
#else
#define MEMPHY_PAGESZ PAGING_PAGESZ
#endif

/*
 * One lock for the free-frame list of every MEMPHY device: the CPU threads
 * (frame allocation, swap, process teardown) all push and pop frames. The
 * critical sections are a few pointer updates, so a single lock is enough.
 */
static pthread_mutex_t memphy_lock = PTHREAD_MUTEX_INITIALIZER;

/*
 *  MEMPHY_mv_csr - move MEMPHY cursor
 *  @mp: memphy struct
 *  @offset: offset
 */
int MEMPHY_mv_csr(struct memphy_struct *mp, addr_t offset)
{
   int numstep = 0;

   mp->cursor = 0;
   while (numstep < offset && numstep < mp->maxsz)
   {
      /* Traverse sequentially */
      mp->cursor = (mp->cursor + 1) % mp->maxsz;
      numstep++;
   }

   return 0;
}

/*
 *  MEMPHY_seq_read - read MEMPHY device
 *  @mp: memphy struct
 *  @addr: address
 *  @value: obtained value
 */
int MEMPHY_seq_read(struct memphy_struct *mp, addr_t addr, BYTE *value)
{
   if (mp == NULL || value == NULL || mp->storage == NULL)
      return -1;

   if (mp->rdmflg)
      return -1; /* Not compatible mode for sequential read */

   if (addr >= (addr_t)mp->maxsz)
      return -1; /* Out of the device */

   MEMPHY_mv_csr(mp, addr);
   *value = (BYTE)mp->storage[mp->cursor];

   return 0;
}

/*
 *  MEMPHY_read read MEMPHY device
 *  @mp: memphy struct
 *  @addr: address
 *  @value: obtained value
 */
int MEMPHY_read(struct memphy_struct *mp, addr_t addr, BYTE *value)
{
   if (mp == NULL || value == NULL || mp->storage == NULL)
      return -1;

   if (mp->rdmflg)
   {
      if (addr >= (addr_t)mp->maxsz)
         return -1; /* Out of the device */
      *value = mp->storage[addr];
   }
   else /* Sequential access device */
      return MEMPHY_seq_read(mp, addr, value);

   return 0;
}

/*
 *  MEMPHY_seq_write - write MEMPHY device
 *  @mp: memphy struct
 *  @addr: address
 *  @data: written data
 */
int MEMPHY_seq_write(struct memphy_struct *mp, addr_t addr, BYTE value)
{

   if (mp == NULL || mp->storage == NULL)
      return -1;

   if (mp->rdmflg)
      return -1; /* Not compatible mode for sequential write */

   if (addr >= (addr_t)mp->maxsz)
      return -1; /* Out of the device */

   MEMPHY_mv_csr(mp, addr);
   mp->storage[mp->cursor] = value;

   return 0;
}

/*
 *  MEMPHY_write-write MEMPHY device
 *  @mp: memphy struct
 *  @addr: address
 *  @data: written data
 */
int MEMPHY_write(struct memphy_struct *mp, addr_t addr, BYTE data)
{
   if (mp == NULL || mp->storage == NULL)
      return -1;

   if (mp->rdmflg)
   {
      if (addr >= (addr_t)mp->maxsz)
         return -1; /* Out of the device */
      mp->storage[addr] = data;
   }
   else /* Sequential access device */
      return MEMPHY_seq_write(mp, addr, data);

   return 0;
}

/*
 *  MEMPHY_format-format MEMPHY device
 *  @mp: memphy struct, its frame lists must already be initialised
 *       (init_memphy does it)
 *
 *  Builds the free-frame list 0, 1, ..., numfp-1. The list is built first and
 *  attached last, so a failed malloc leaves the device untouched.
 */
int MEMPHY_format(struct memphy_struct *mp, int pagesz)
{
   struct framephy_struct *head = NULL;
   struct framephy_struct **tail = &head;
   int numfp, iter;

   if (mp == NULL || pagesz <= 0)
      return -1;

   /* This setting come with fixed constant PAGESZ */
   numfp = mp->maxsz / pagesz;

   if (numfp <= 0)
      return -1;

   for (iter = 0; iter < numfp; iter++)
   {
      struct framephy_struct *fp = malloc(sizeof(struct framephy_struct));

      if (fp == NULL)
      {
         while (head != NULL)
         {
            struct framephy_struct *next = head->fp_next;
            free(head);
            head = next;
         }
         return -1;
      }

      fp->fpn = iter;
      fp->fp_next = NULL;
      fp->owner = NULL;
      *tail = fp;
      tail = &fp->fp_next;
   }

   pthread_mutex_lock(&memphy_lock);
   mp->free_fp_list = head;
   pthread_mutex_unlock(&memphy_lock);

   return 0;
}

/*
 *  MEMPHY_get_freefp - take the first free frame
 *  @mp: memphy struct
 *  @retfpn: returned frame number
 *  @ret: 0 on success, -1 if there is no free frame
 *
 *  The frame leaves the list for good: MEMPHY is used up until it is
 *  exhausted, MEMPHY_put_freefp gives a frame back.
 */
int MEMPHY_get_freefp(struct memphy_struct *mp, addr_t *retfpn)
{
   struct framephy_struct *fp;

   if (mp == NULL || retfpn == NULL)
      return -1;

   pthread_mutex_lock(&memphy_lock);
   fp = mp->free_fp_list;

   if (fp == NULL)
   {
      pthread_mutex_unlock(&memphy_lock);
      return -1;
   }

   *retfpn = fp->fpn;
   mp->free_fp_list = fp->fp_next;
   pthread_mutex_unlock(&memphy_lock);

   free(fp);

   return 0;
}

/*
 *  MEMPHY_dump - print the non-zero bytes of the device
 *  @mp: memphy struct
 */
int MEMPHY_dump(struct memphy_struct *mp)
{
   int i;

   if (mp == NULL || mp->storage == NULL)
      return -1;

   printf("===== PHYSICAL MEMORY DUMP =====\n");
   for (i = 0; i < mp->maxsz; i++)
   {
      if (mp->storage[i] != 0)
         printf("BYTE %08x: %d\n", i, (int)(unsigned char)mp->storage[i]);
   }
   printf("===== PHYSICAL MEMORY END-DUMP =====\n");

   return 0;
}

/*
 *  MEMPHY_put_freefp - give a frame back to the free list
 *  @mp: memphy struct
 *  @fpn: frame number, must be a frame of this device
 *  @ret: 0 on success, -1 if fpn is not a frame of the device
 */
int MEMPHY_put_freefp(struct memphy_struct *mp, addr_t fpn)
{
   struct framephy_struct *newnode;

   if (mp == NULL || fpn >= (addr_t)(mp->maxsz / MEMPHY_PAGESZ))
      return -1;

   newnode = malloc(sizeof(struct framephy_struct));
   if (newnode == NULL)
      return -1;

   /* Create new node with value fpn */
   newnode->fpn = fpn;
   newnode->owner = NULL;

   pthread_mutex_lock(&memphy_lock);
   newnode->fp_next = mp->free_fp_list;
   mp->free_fp_list = newnode;
   pthread_mutex_unlock(&memphy_lock);

   return 0;
}

/*
 *  Init MEMPHY struct
 *
 *  The caller may pass an uninitialised struct (os.c does), and a device of
 *  size 0 (unused swap) or smaller than one page never reaches
 *  MEMPHY_format, so every field is set here first. Such a device has no
 *  frame: MEMPHY_get_freefp fails on it.
 */
int init_memphy(struct memphy_struct *mp, addr_t max_size, int randomflg)
{
   if (mp == NULL)
      return -1;

   mp->storage = NULL;
   mp->maxsz = 0;
   mp->cursor = 0;
   mp->rdmflg = (randomflg != 0) ? 1 : 0;
   mp->free_fp_list = NULL;
   mp->used_fp_list = NULL;

   if (max_size == 0)
      return 0; /* Unused device */

   if (max_size > (addr_t)INT_MAX) /* maxsz is an int */
   {
      printf("[ERROR] %s: size %llu does not fit in struct memphy_struct\n",
             __func__, (unsigned long long)max_size);
      return -1;
   }

   mp->storage = (BYTE *)calloc(max_size, sizeof(BYTE));
   if (mp->storage == NULL)
      return -1;
   mp->maxsz = (int)max_size;

   /* A device smaller than one page keeps its storage but has no frame */
   MEMPHY_format(mp, MEMPHY_PAGESZ);

   return 0;
}

// #endif

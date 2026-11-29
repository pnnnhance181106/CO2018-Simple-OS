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
      fp->pin_count = 0;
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
 *  Move the frame from the free list to the used list and associate its
 *  address-space owner. MEMPHY_put_freefp moves it back.
 */
int MEMPHY_get_freefp_owned(struct memphy_struct *mp, addr_t *retfpn,
                            struct mm_struct *owner)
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
   fp->owner = owner;
   fp->fp_next = mp->used_fp_list;
   mp->used_fp_list = fp;
   pthread_mutex_unlock(&memphy_lock);

   return 0;
}

int MEMPHY_get_freefp(struct memphy_struct *mp, addr_t *retfpn)
{
   return MEMPHY_get_freefp_owned(mp, retfpn, NULL);
}

/*
 * Reserve a physically contiguous run of free frames, bounded by max_fpn.
 * The bitmap and list update share the free-frame lock so other allocators
 * cannot take part of the run during the operation.
 */
int MEMPHY_get_freefp_range_owned(struct memphy_struct *mp, int page_count,
                                  addr_t max_fpn, addr_t *first_fpn,
                                  struct mm_struct *owner)
{
   struct framephy_struct **link;
   struct framephy_struct *fp;
   unsigned char *available;
   addr_t frame_count, highest_fpn, start_fpn;
   size_t bitmap_size;
   int found = 0, run_length = 0;

   if (mp == NULL || first_fpn == NULL || page_count <= 0 || mp->maxsz <= 0)
      return -1;

   frame_count = (addr_t)mp->maxsz / MEMPHY_PAGESZ;
   if ((addr_t)page_count > frame_count)
      return -1;

   highest_fpn = frame_count - 1;
   if (max_fpn < highest_fpn)
      highest_fpn = max_fpn;
   if ((addr_t)page_count - 1 > highest_fpn)
      return -1;

   bitmap_size = (size_t)(frame_count / 8 + (frame_count % 8 != 0));
   available = (unsigned char *)calloc(bitmap_size, sizeof(*available));
   if (available == NULL)
      return -1;

   pthread_mutex_lock(&memphy_lock);
   for (fp = mp->free_fp_list; fp != NULL; fp = fp->fp_next)
   {
      if (fp->fpn < frame_count && fp->fpn <= highest_fpn)
         available[fp->fpn / 8] |= (unsigned char)(1U << (fp->fpn % 8));
   }

   for (start_fpn = 0; start_fpn <= highest_fpn; start_fpn++)
   {
      if ((available[start_fpn / 8] &
           (unsigned char)(1U << (start_fpn % 8))) != 0)
      {
         run_length++;
         if (run_length == page_count)
         {
            start_fpn -= (addr_t)page_count - 1;
            found = 1;
            break;
         }
      }
      else
         run_length = 0;
   }

   if (found)
   {
      int run_frames = 0;

      for (fp = mp->free_fp_list; fp != NULL; fp = fp->fp_next)
      {
         if (fp->fpn >= start_fpn &&
             fp->fpn - start_fpn < (addr_t)page_count)
            run_frames++;
      }

      if (run_frames != page_count)
         found = 0;
   }

   if (found)
   {
      link = &mp->free_fp_list;
      while (*link != NULL)
      {
         fp = *link;
         if (fp->fpn >= start_fpn &&
             fp->fpn - start_fpn < (addr_t)page_count)
         {
            *link = fp->fp_next;
            fp->owner = owner;
            fp->fp_next = mp->used_fp_list;
            mp->used_fp_list = fp;
         }
         else
            link = &fp->fp_next;
      }
      *first_fpn = start_fpn;
   }
   pthread_mutex_unlock(&memphy_lock);

   free(available);
   return found ? 0 : -1;
}

int MEMPHY_get_freefp_range(struct memphy_struct *mp, int page_count,
                            addr_t max_fpn, addr_t *first_fpn)
{
   return MEMPHY_get_freefp_range_owned(mp, page_count, max_fpn, first_fpn,
                                        NULL);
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
 *  @ret: 0 on success, -1 if fpn is invalid or is not currently allocated
 */
int MEMPHY_put_freefp(struct memphy_struct *mp, addr_t fpn)
{
   struct framephy_struct **link;
   struct framephy_struct *node;

   if (mp == NULL || mp->maxsz <= 0 ||
       fpn >= (addr_t)(mp->maxsz / MEMPHY_PAGESZ))
      return -1;

   pthread_mutex_lock(&memphy_lock);
   link = &mp->used_fp_list;
   while (*link != NULL && (*link)->fpn != fpn)
      link = &(*link)->fp_next;

   if (*link == NULL || (*link)->pin_count > 0)
   {
      pthread_mutex_unlock(&memphy_lock);
      return -1;
   }

   node = *link;
   *link = node->fp_next;
   node->owner = NULL;
   node->pin_count = 0;
   node->fp_next = mp->free_fp_list;
   mp->free_fp_list = node;
   pthread_mutex_unlock(&memphy_lock);

   return 0;
}

/* Return a contiguous run to the free-frame list as one operation. */
int MEMPHY_put_freefp_range(struct memphy_struct *mp, addr_t first_fpn,
                            int page_count)
{
   struct framephy_struct **link;
   struct framephy_struct *node;
   addr_t frame_count, offset;

   if (mp == NULL || page_count <= 0 || mp->maxsz <= 0)
      return -1;

   frame_count = (addr_t)mp->maxsz / MEMPHY_PAGESZ;
   if (first_fpn >= frame_count ||
       (addr_t)page_count > frame_count - first_fpn)
      return -1;

   pthread_mutex_lock(&memphy_lock);
   for (offset = 0; offset < (addr_t)page_count; offset++)
   {
      addr_t target = first_fpn + offset;
      node = mp->used_fp_list;
      while (node != NULL && node->fpn != target)
         node = node->fp_next;
      if (node == NULL || node->pin_count > 0)
      {
         pthread_mutex_unlock(&memphy_lock);
         return -1;
      }
   }

   for (offset = 0; offset < (addr_t)page_count; offset++)
   {
      addr_t target = first_fpn + offset;
      link = &mp->used_fp_list;
      while ((*link)->fpn != target)
         link = &(*link)->fp_next;
      node = *link;
      *link = node->fp_next;
      node->owner = NULL;
      node->fp_next = mp->free_fp_list;
      mp->free_fp_list = node;
   }
   pthread_mutex_unlock(&memphy_lock);

   return 0;
}

int MEMPHY_frame_owned(struct memphy_struct *mp, addr_t fpn,
                       struct mm_struct *owner)
{
   struct framephy_struct *fp;
   int owned = 0;

   if (mp == NULL || owner == NULL)
      return 0;

   pthread_mutex_lock(&memphy_lock);
   for (fp = mp->used_fp_list; fp != NULL; fp = fp->fp_next)
   {
      if (fp->fpn == fpn)
      {
         owned = fp->owner == owner;
         break;
      }
   }
   pthread_mutex_unlock(&memphy_lock);
   return owned;
}

int MEMPHY_pin_frame(struct memphy_struct *mp, addr_t fpn)
{
   struct framephy_struct *fp;
   int ret = -1;

   if (mp == NULL)
      return -1;

   pthread_mutex_lock(&memphy_lock);
   for (fp = mp->used_fp_list; fp != NULL; fp = fp->fp_next)
   {
      if (fp->fpn == fpn)
      {
         if (fp->pin_count < UINT_MAX)
         {
            fp->pin_count++;
            ret = 0;
         }
         break;
      }
   }
   pthread_mutex_unlock(&memphy_lock);
   return ret;
}

int MEMPHY_unpin_frame(struct memphy_struct *mp, addr_t fpn)
{
   struct framephy_struct *fp;
   int ret = -1;

   if (mp == NULL)
      return -1;

   pthread_mutex_lock(&memphy_lock);
   for (fp = mp->used_fp_list; fp != NULL; fp = fp->fp_next)
   {
      if (fp->fpn == fpn)
      {
         if (fp->pin_count > 0)
         {
            fp->pin_count--;
            ret = 0;
         }
         break;
      }
   }
   pthread_mutex_unlock(&memphy_lock);
   return ret;
}

int MEMPHY_is_pinned(struct memphy_struct *mp, addr_t fpn)
{
   struct framephy_struct *fp;
   int pinned = 0;

   if (mp == NULL)
      return 0;

   pthread_mutex_lock(&memphy_lock);
   for (fp = mp->used_fp_list; fp != NULL; fp = fp->fp_next)
   {
      if (fp->fpn == fpn)
      {
         pinned = fp->pin_count > 0;
         break;
      }
   }
   pthread_mutex_unlock(&memphy_lock);
   return pinned;
}

int MEMPHY_release_owner(struct memphy_struct *mp, struct mm_struct *owner)
{
   struct framephy_struct **link;
   struct framephy_struct *fp;
   int released = 0;

   if (mp == NULL || owner == NULL)
      return -1;

   pthread_mutex_lock(&memphy_lock);
   for (fp = mp->used_fp_list; fp != NULL; fp = fp->fp_next)
   {
      if (fp->owner == owner && fp->pin_count > 0)
      {
         pthread_mutex_unlock(&memphy_lock);
         return -1;
      }
   }

   link = &mp->used_fp_list;
   while (*link != NULL)
   {
      fp = *link;
      if (fp->owner == owner)
      {
         *link = fp->fp_next;
         fp->owner = NULL;
         fp->fp_next = mp->free_fp_list;
         mp->free_fp_list = fp;
         released++;
      }
      else
         link = &fp->fp_next;
   }
   pthread_mutex_unlock(&memphy_lock);
   return released;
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

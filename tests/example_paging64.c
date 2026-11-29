#include <stdio.h>
#include <string.h>
#include <inttypes.h>
#include "mm64.h"
static const char *err(int r){switch(r){case 0:return "OK";case MM64_ERR_INVAL:return "INVAL";case MM64_ERR_NONCANONICAL:return "NONCANONICAL";case MM64_ERR_KERNEL:return "KERNEL";case MM64_ERR_UNMAPPED:return "UNMAPPED";case MM64_ERR_SWAPPED:return "SWAPPED";default:return "?";}}
static void tr(struct mm_struct *mm, uint64_t va, int user){
  struct mm64_acc_stats a0,a1; uint64_t pa=0; int r;
  mm64_get_acc_stats(&a0); r=mm64_translate(mm,va,user,&pa); mm64_get_acc_stats(&a1);
  printf("translate(0x%" PRIx64 ", %s) -> %s", va, user?"user":"kernel", err(r));
  if(r==0) printf(" paddr=0x%" PRIx64, pa);
  printf("   [table_reads +%" PRIu64 ", data_access +%" PRIu64 "]\n", a1.table_reads-a0.table_reads, a1.data_access-a0.data_access);
}
int main(void){
  struct mm_struct mm; memset(&mm,0,sizeof mm);
  uint64_t va=0x39ffe1d9c9123ULL, base=va&~0xfffULL; addr_t g,p4,pu,pm,pt;
  get_pd_from_address(va,&g,&p4,&pu,&pm,&pt);
  printf("vaddr=0x%" PRIx64 " PGD=0x%" PRIx64 " P4D=0x%" PRIx64 " PUD=0x%" PRIx64 " PMD=0x%" PRIx64 " PT=0x%" PRIx64 " off=0x%" PRIx64 "\n",va,(uint64_t)g,(uint64_t)p4,(uint64_t)pu,(uint64_t)pm,(uint64_t)pt,(uint64_t)PAGING64_ADDR_OFFST(va));
  uint64_t *pte=mm64_get_pte(&mm,PAGING64_PGN(base),1);
  init_pte(pte,1,5,0,0,0,0);
  printf("PTE=0x%" PRIx64 " (present bit31, FPN=5)\n",*pte);
  mm64_reset_acc_stats();
  tr(&mm,va,1);                       /* mapped */
  tr(&mm,base+0x1000+0x10,1);         /* same PT table, next entry empty */
  tr(&mm,(0x04ULL<<48)|0x1000,1);     /* other PGD slot -> fails at level 0 */
  pte=mm64_get_pte(&mm,PAGING64_PGN(base)+2,1); init_pte(pte,0,0,0,1,0,7);
  tr(&mm,base+0x2000,1);              /* swapped */
  tr(&mm,0xff00000000001000ULL,1);    /* kernel from user */
  tr(&mm,0x0100000000000000ULL,1);    /* non canonical */
  struct mm64_tbl_stats ts; mm64_get_tbl_stats(&mm,&ts);
  printf("tables/level: %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64 " bytes=%" PRIu64 " mapped=%" PRIu64 " swapped=%" PRIu64 "\n",ts.tables[0],ts.tables[1],ts.tables[2],ts.tables[3],ts.tables[4],ts.bytes,ts.mapped_pages,ts.swapped_pages);
  mm64_print_stats(&mm);
  mm64_free_tables(&mm); return 0; }

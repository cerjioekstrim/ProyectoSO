// Physical memory allocator, for user processes,
// kernel stacks, page-table pages,
// and pipe buffers. Allocates whole 4096-byte pages.

#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "spinlock.h"
#include "riscv.h"
#include "defs.h"

void freerange(void *pa_start, void *pa_end);

extern char end[]; // first address after kernel.
                   // defined by kernel.ld.

struct run {
  struct run *next;
};

struct {
  struct spinlock lock;
  struct run *freelist;
} kmem;

// REQ B: Arreglo para llevar la cuenta de cuántos procesos apuntan a cada página.
// PHYSTOP (tope de RAM) / PGSIZE (4096) nos da exactamente el total de páginas del sistema.
int ref_count[PHYSTOP / PGSIZE]; 
struct spinlock ref_lock; // El lock para evitar que dos forks simultáneos sumen mal.

void
kinit()
{
  initlock(&kmem.lock, "kmem");
  initlock(&ref_lock, "ref_count"); // REQ B: Inicializamos nuestro lock al bootear.
  freerange(end, (void *)PHYSTOP);
}

void
freerange(void *pa_start, void *pa_end)
{
  char *p;
  p = (char *)PGROUNDUP((uint64)pa_start);
  for (; p + PGSIZE <= (char *)pa_end; p += PGSIZE)
    kfree(p);
}

// Free the page of physical memory pointed at by pa,
// which normally should have been returned by a
// call to kalloc().  (The exception is when
// initializing the allocator; see kinit above.)
void
kfree(void *pa)
{
  struct run *r;

  if (((uint64)pa % PGSIZE) != 0 || (char *)pa < end || (uint64)pa >= PHYSTOP)
    panic("kfree");

  // Fill with junk to catch dangling refs.
  memset(pa, 1, PGSIZE);

  r = (struct run *)pa;

  acquire(&kmem.lock);
  r->next = kmem.freelist;
  kmem.freelist = r;
  release(&kmem.lock);
}

// Allocate one 4096-byte page of physical memory.
// Returns a pointer that the kernel can use.
// Returns 0 if the memory cannot be allocated.
void *
kalloc(void)
{
  struct run *r;

  acquire(&kmem.lock);
  r = kmem.freelist;
  if (r)
    kmem.freelist = r->next;
  release(&kmem.lock);

  if (r)
    memset((char *)r, 5, PGSIZE); // fill with junk
  return (void *)r;
}

// REQ B: función la llamamos desde el fork para sumarle 1 al contador.
void
inc_ref(uint64 pa)
{
  // pa es la dirección física bruta (ej: 0x80004000). Al dividirla por PGSIZE (4096),
  // sacamos el índice exacto de esa página en nuestro arreglo (ej: índice 524292).
  int index = pa / PGSIZE; 
  
  acquire(&ref_lock); // Bloqueamos para que nadie más toque el arreglo en este milisegundo
  ref_count[index]++; // Le sumamos 1 porque el hijo nuevo ahora también usa esta memoria
  release(&ref_lock); // Soltamos el lock
}

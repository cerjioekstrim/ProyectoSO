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
// La RAM va de KERNBASE a PHYSTOP, así que indexamos desde KERNBASE para no
// desperdiciar memoria del kernel en direcciones que no existen.
#define INDICE_PAGINA(pa) (((uint64)(pa) - KERNBASE) / PGSIZE)
int ref_count[(PHYSTOP - KERNBASE) / PGSIZE];
struct spinlock
  ref_lock; // El lock para evitar que dos forks simultáneos sumen mal.

void
kinit()
{
  initlock(&kmem.lock, "kmem");
  initlock(&ref_lock,
           "ref_count"); // REQ B: Inicializamos nuestro lock al bootear.
  freerange(end, (void *)PHYSTOP);
}

void
freerange(void *pa_start, void *pa_end)
{
  char *p;
  p = (char *)PGROUNDUP((uint64)pa_start);
  for (; p + PGSIZE <= (char *)pa_end; p += PGSIZE) {
    // REQ B: kfree decrementa el contador; al arrancar partimos en 1 para que
    // llegue a 0 y la página entre a la lista de libres.
    ref_count[INDICE_PAGINA(p)] = 1;
    kfree(p);
  }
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

  // REQ B: solo se devuelve la página cuando nadie más la usa.
  acquire(&ref_lock);
  if (ref_count[INDICE_PAGINA(pa)] < 1)
    panic("kfree: contador de referencias invalido");
  ref_count[INDICE_PAGINA(pa)]--;
  if (ref_count[INDICE_PAGINA(pa)] > 0) {
    release(&ref_lock);
    return; // todavía hay otros procesos apuntando a esta página
  }
  release(&ref_lock);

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

  if (r) {
    memset((char *)r, 5, PGSIZE); // fill with junk
    // REQ B: página recién entregada, un solo dueño.
    acquire(&ref_lock);
    ref_count[INDICE_PAGINA(r)] = 1;
    release(&ref_lock);
  }
  return (void *)r;
}

// REQ B: función la llamamos desde el fork para sumarle 1 al contador.
void
inc_ref(uint64 pa)
{
  // Restamos KERNBASE y dividimos por PGSIZE para obtener el índice de la
  // página en el arreglo.
  int indice = INDICE_PAGINA(pa);

  acquire(&ref_lock); // Bloqueamos para que nadie más toque el arreglo
  if (ref_count[indice] < 1)
    panic("inc_ref: pagina sin dueño");
  ref_count[indice]++; // El hijo nuevo ahora también usa esta memoria
  release(&ref_lock);
}

// REQ B: devuelve cuántos procesos apuntan a la página física pa.
int
cantidad_ref(uint64 pa)
{
  int cantidad;

  acquire(&ref_lock);
  cantidad = ref_count[INDICE_PAGINA(pa)];
  release(&ref_lock);
  return cantidad;
}

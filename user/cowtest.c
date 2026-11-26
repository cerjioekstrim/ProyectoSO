// cowtest: pruebas de Copy-on-Write para xv6 (Hito 3).
// Cada prueba imprime "ok" si pasa; si alguna falla se aborta con exit(1).
// Si todas pasan se imprime ALL COW TESTS PASSED.

#include "kernel/types.h"
#include "kernel/memlayout.h"
#include "user/user.h"

#define TAM_PAGINA    4096
#define MEMORIA_TOTAL ((int)(PHYSTOP - KERNBASE))

static char
  tampon_global[3 * TAM_PAGINA]; // vive en .bss, queda compartido tras fork
static int contador_global = 0;

void
falla(char *mensaje)
{
  printf("FALLO: %s\n", mensaje);
  exit(1);
}

// Espera a un hijo y devuelve su estado de salida.
int
esperar_hijo(void)
{
  int estado = 0;
  if (wait(&estado) < 0)
    falla("wait");
  return estado;
}

// read() sobre una tuberia puede devolver menos bytes de los pedidos.
int
leer_completo(int descriptor, char *destino, int largo)
{
  int leidos = 0;
  while (leidos < largo) {
    int n = read(descriptor, destino + leidos, largo - leidos);
    if (n <= 0)
      return -1;
    leidos += n;
  }
  return leidos;
}

// Padre reserva ~2/3 de la RAM y hace fork. Sin COW, copiar todo no cabe en
// memoria y el fork falla. El hijo verifica que ve los datos del padre.
void
prueba_simple(void)
{
  int tamano_region = (MEMORIA_TOTAL / 3) * 2;
  char *region = sbrk(tamano_region);
  int i;

  if (region == SBRK_ERROR)
    falla("simple: sbrk");

  for (i = 0; i < tamano_region; i += TAM_PAGINA)
    region[i] = (char)(i / TAM_PAGINA);

  int pid = fork();
  if (pid < 0)
    falla("simple: fork (no hay COW?)");
  if (pid == 0) {
    for (i = 0; i < tamano_region; i += TAM_PAGINA)
      if (region[i] != (char)(i / TAM_PAGINA))
        exit(1);
    exit(0);
  }
  if (esperar_hijo() != 0)
    falla("simple: el hijo no ve los datos del padre");

  if (sbrk(-tamano_region) == SBRK_ERROR)
    falla("simple: sbrk negativo");
  printf("prueba simple: ok\n");
}

// Padre e hijos escriben en la misma region; cada uno debe ver solo lo suyo.
void
prueba_aislamiento(void)
{
  int tamano_region = 16 * TAM_PAGINA;
  char *region = sbrk(tamano_region);
  int i, hijo;

  if (region == SBRK_ERROR)
    falla("aislamiento: sbrk");
  memset(region, 'P', tamano_region);

  for (hijo = 0; hijo < 3; hijo++) {
    int pid = fork();
    if (pid < 0)
      falla("aislamiento: fork");
    if (pid == 0) {
      // el hijo escribe su propio patron en todas las paginas
      memset(region, 'A' + hijo, tamano_region);
      for (i = 0; i < tamano_region; i++)
        if (region[i] != 'A' + hijo)
          exit(1);
      exit(0);
    }
  }
  // el padre escribe despues de los forks, mientras los hijos corren
  for (i = 0; i < tamano_region; i += TAM_PAGINA)
    region[i] = 'Q';
  for (hijo = 0; hijo < 3; hijo++)
    if (esperar_hijo() != 0)
      falla("aislamiento: un hijo vio datos ajenos");

  for (i = 0; i < tamano_region; i++) {
    char esperado = (i % TAM_PAGINA == 0) ? 'Q' : 'P';
    if (region[i] != esperado)
      falla("aislamiento: el padre vio escrituras de los hijos");
  }
  if (sbrk(-tamano_region) == SBRK_ERROR)
    falla("aislamiento: sbrk negativo");
  printf("prueba aislamiento: ok\n");
}

// El kernel escribe (copyout) y lee (copyin) sobre paginas COW compartidas.
void
prueba_copyout_copyin(void)
{
  int tuberia_datos[2], aviso_hijo_a_padre[2], aviso_padre_a_hijo[2];
  int largo = sizeof(tampon_global);
  int i;
  char caracter;

  memset(tampon_global, 'P', largo);
  if (pipe(tuberia_datos) < 0 || pipe(aviso_hijo_a_padre) < 0 ||
      pipe(aviso_padre_a_hijo) < 0)
    falla("copyout: pipe");

  int pid = fork();
  if (pid < 0)
    falla("copyout: fork");

  if (pid == 0) {
    // 1) el hijo recibe datos con read(): el kernel escribe en una pagina COW
    if (leer_completo(tuberia_datos[0], tampon_global, largo) != largo)
      exit(1);
    for (i = 0; i < largo; i++)
      if (tampon_global[i] != 'H')
        exit(2);
    // 2) avisa al padre y espera a que el padre haya escrito en su copia
    write(aviso_hijo_a_padre[1], "x", 1);
    if (read(aviso_padre_a_hijo[0], &caracter, 1) != 1)
      exit(3);
    // 3) el hijo no debe ver lo que el padre recibio con read()
    for (i = 0; i < largo; i++)
      if (tampon_global[i] != 'H')
        exit(4);
    // 4) copyin: el hijo manda parte de su pagina (cabe en el buffer del pipe)
    if (write(tuberia_datos[1], tampon_global, 256) != 256)
      exit(5);
    exit(0);
  }

  // padre: manda 'H' al hijo (copyin sobre pagina COW compartida)
  char *datos_h = malloc(largo);
  if (datos_h == 0)
    falla("copyout: malloc");
  memset(datos_h, 'H', largo);
  if (write(tuberia_datos[1], datos_h, largo) != largo)
    falla("copyout: write");
  free(datos_h);

  // espera aviso del hijo; luego el padre recibe con read() en SU pagina
  if (read(aviso_hijo_a_padre[0], &caracter, 1) != 1)
    falla("copyout: aviso");
  char *datos_z = malloc(largo);
  if (datos_z == 0)
    falla("copyout: malloc 2");
  memset(datos_z, 'Z', largo);
  // se manda a si mismo: escribe en tuberia y lee sobre tampon_global (COW)
  int tuberia_propia[2];
  if (pipe(tuberia_propia) < 0)
    falla("copyout: pipe propia");
  int enviados = 0, recibidos = 0;
  while (recibidos < largo) {
    int n = write(tuberia_propia[1], datos_z + enviados,
                  (largo - enviados > 512) ? 512 : largo - enviados);
    if (n < 0)
      falla("copyout: write propio");
    enviados += n;
    int m = read(tuberia_propia[0], tampon_global + recibidos, n);
    if (m != n)
      falla("copyout: read propio");
    recibidos += m;
  }
  free(datos_z);
  for (i = 0; i < largo; i++)
    if (tampon_global[i] != 'Z')
      falla("copyout: el padre no recibio sus datos");
  write(aviso_padre_a_hijo[1], "y", 1); // el hijo ya puede comprobar su copia

  if (esperar_hijo() != 0)
    falla("copyout: el hijo vio datos del padre");
  char recibido[256];
  if (leer_completo(tuberia_datos[0], recibido, 256) != 256)
    falla("copyout: no llego lo que mando el hijo");
  for (i = 0; i < 256; i++)
    if (recibido[i] != 'H')
      falla("copyout: datos del hijo incorrectos");
  printf("prueba copyout/copyin: ok\n");
}

// Arbol de procesos: cada nivel hace dos forks y todos escriben una global.
void
bifurcar_en_arbol(int profundidad)
{
  int i;
  contador_global++; // escritura sobre pagina COW
  if (profundidad == 0)
    return;
  for (i = 0; i < 2; i++) {
    int pid = fork();
    if (pid < 0)
      exit(1);
    if (pid == 0) {
      bifurcar_en_arbol(profundidad - 1);
      exit(0);
    }
  }
  for (i = 0; i < 2; i++) {
    int estado = 0;
    wait(&estado);
    if (estado != 0)
      exit(1);
  }
}

void
prueba_arbol(void)
{
  int pid = fork();
  if (pid < 0)
    falla("arbol: fork");
  if (pid == 0) {
    bifurcar_en_arbol(4); // 1+2+4+8+16 = 31 procesos
    exit(0);
  }
  if (esperar_hijo() != 0)
    falla("arbol: fallo un proceso");
  printf("prueba arbol de forks: ok\n");
}

// Muchos fork/exit con escrituras: si el contador de referencias o kfree
// pierden paginas, la memoria se agota antes de terminar.
void
prueba_fugas(void)
{
  int tamano_region = 8 * 1024 * 1024;
  char *region = sbrk(tamano_region);
  int iteracion, i;

  if (region == SBRK_ERROR)
    falla("fugas: sbrk");
  memset(region, 1, tamano_region);

  for (iteracion = 0; iteracion < 40; iteracion++) {
    int pid = fork();
    if (pid < 0)
      falla("fugas: fork fallo (se perdio memoria)");
    if (pid == 0) {
      for (i = 0; i < tamano_region; i += TAM_PAGINA)
        region[i]++;
      exit(0);
    }
    if (esperar_hijo() != 0)
      falla("fugas: el hijo fallo (sin memoria?)");
    // el padre tambien escribe: queda como unico dueno y no debe copiar
    for (i = 0; i < tamano_region; i += TAM_PAGINA)
      region[i] = 1;
  }
  if (sbrk(-tamano_region) == SBRK_ERROR)
    falla("fugas: sbrk negativo");
  printf("prueba fugas: ok\n");
}

// Agota la memoria a proposito: varios hijos escriben toda una region grande.
// Algunos moriran por falta de memoria, pero el kernel no debe hacer panic y,
// al terminar, toda la memoria debe poder reutilizarse.
void
prueba_agotar_memoria(void)
{
  int tamano_region = MEMORIA_TOTAL / 3;
  char *region = sbrk(tamano_region);
  int hijo, i;

  if (region == SBRK_ERROR)
    falla("agotar: sbrk");
  memset(region, 7, tamano_region);

  for (hijo = 0; hijo < 4; hijo++) {
    int pid = fork();
    if (pid < 0)
      break; // sin memoria para el proceso: es esperable
    if (pid == 0) {
      for (i = 0; i < tamano_region; i += TAM_PAGINA)
        region[i] = 9;
      exit(0);
    }
  }
  while (wait(0) >= 0)
    ; // se ignora el estado: los que murieron por falta de memoria salen con -1

  for (i = 0; i < tamano_region; i += TAM_PAGINA)
    if (region[i] != 7)
      falla("agotar: el padre perdio sus datos");

  // toda la memoria de los hijos debio devolverse: debe caber otra region igual
  char *otra_region = sbrk(tamano_region);
  if (otra_region == SBRK_ERROR)
    falla("agotar: la memoria no se libero");
  memset(otra_region, 3, tamano_region);
  sbrk(-2 * tamano_region);
  printf("prueba agotar memoria: ok\n");
}

int
main(int argc, char *argv[])
{
  prueba_simple();
  prueba_aislamiento();
  prueba_copyout_copyin();
  prueba_arbol();
  prueba_fugas();
  prueba_agotar_memoria();
  printf("ALL COW TESTS PASSED\n");
  exit(0);
}

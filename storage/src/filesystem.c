#include "filesystem.h"
#include <sys/mman.h>
#include <sys/stat.h>
#include <commons/bitarray.h>


/* ===== FORMATO FAT32_TRAIN ===== */

#define FIRMA           "FAT32_TRAIN"
#define ARCHIVO_VOLUMEN "fat32_train.dat"

#define FAT_LIBRE     0x00000000
#define FAT_FIN       0x0FFFFFFF
#define FAT_RESERVADO 0x0FFFFFFE
#define FAT_MASCARA   0x0FFFFFFF

#define ENTRADA_LIBRE   0
#define ENTRADA_OCUPADA 1


/* ===== ESTADO DEL VOLUMEN ===== */

static FILE*  archivo_volumen = NULL;
static void*  volumen = NULL;
static size_t tamanio_volumen;

static uint32_t tam_bloque;
static uint32_t cant_bloques;
static uint32_t bloques_directorio;
static uint32_t inicio_directorio;
static uint32_t inicio_datos;
static uint32_t entradas_por_bloque;
static uint32_t cant_entradas;
static uint32_t retardo_acceso;

static uint32_t*             fat;
static t_entrada_directorio* directorio;
static t_bitarray*           bitmap_bloques;

static pthread_mutex_t mutex_fs = PTHREAD_MUTEX_INITIALIZER;


/* ===== ACCESO A BLOQUES ===== */

static uint32_t minimo(uint32_t a, uint32_t b)
{
    return a < b ? a : b;
}

static void* bloque(uint32_t numero)
{
    return volumen + (size_t) numero * tam_bloque;
}

static void esperar_acceso_bloque(void)
{
    usleep(retardo_acceso * 1000);
}

static uint32_t fat_leer(uint32_t entrada)
{
    esperar_acceso_bloque();
    uint32_t valor = fat[entrada] & FAT_MASCARA;
    log_info(logger, "## Acceso FAT - Entrada: %u - Valor: 0x%08X", entrada, valor);
    return valor;
}

static void fat_escribir(uint32_t entrada, uint32_t valor)
{
    esperar_acceso_bloque();
    fat[entrada] = valor;
    log_info(logger, "## Acceso FAT - Entrada: %u - Valor: 0x%08X", entrada, valor);
}

static void bloque_leer(char* nombre, uint32_t numero, void* destino, uint32_t bytes)
{
    esperar_acceso_bloque();
    memcpy(destino, bloque(numero), bytes);
    log_info(logger, "## Acceso Bloque - Checkpoint: %s - Bloque: %u", nombre, numero);
}

static void bloque_escribir(char* nombre, uint32_t numero, void* origen, uint32_t bytes)
{
    esperar_acceso_bloque();
    memcpy(bloque(numero), origen, bytes);
    memset(bloque(numero) + bytes, 0, tam_bloque - bytes);
    log_info(logger, "## Acceso Bloque - Checkpoint: %s - Bloque: %u", nombre, numero);
}


/* ===== DIRECTORIO ===== */

static bool nombre_valido(char* nombre)
{
    return !string_is_empty(nombre) && strlen(nombre) < TAM_NOMBRE_CHECKPOINT;
}

static int buscar_entrada(char* nombre, int* libre)
{
    *libre = -1;
    for (uint32_t i = 0; i < cant_entradas; i++) {
        if (i % entradas_por_bloque == 0) esperar_acceso_bloque();

        if (directorio[i].estado == ENTRADA_LIBRE) {
            if (*libre == -1) *libre = i;
        } else if (strncmp(directorio[i].nombre, nombre, TAM_NOMBRE_CHECKPOINT) == 0) {
            return i;
        }
    }
    return -1;
}

static void escribir_entrada(uint32_t indice, t_entrada_directorio* entrada)
{
    esperar_acceso_bloque();
    directorio[indice] = *entrada;
}


/* ===== BITMAP DE BLOQUES ===== */

static void bitmap_crear(void)
{
    size_t bytes = (cant_bloques + 7) / 8;
    bitmap_bloques = bitarray_create_with_mode(calloc(bytes, 1), bytes, LSB_FIRST);

    for (uint32_t i = 0; i < cant_bloques; i++) {
        if ((fat[i] & FAT_MASCARA) != FAT_LIBRE) bitarray_set_bit(bitmap_bloques, i);
    }
}

static bool buscar_bloques_libres(uint32_t cantidad, uint32_t* bloques)
{
    uint32_t encontrados = 0;
    for (uint32_t i = inicio_datos; i < cant_bloques && encontrados < cantidad; i++) {
        if (!bitarray_test_bit(bitmap_bloques, i)) bloques[encontrados++] = i;
    }
    return encontrados == cantidad;
}


/* ===== CADENAS DE BLOQUES ===== */

static uint32_t bloques_necesarios(uint32_t tamanio)
{
    return tamanio == 0 ? 1 : (tamanio - 1) / tam_bloque + 1;
}

static void leer_cadena(t_entrada_directorio* entrada, uint32_t* cadena, uint32_t cantidad)
{
    cadena[0] = entrada->primer_bloque;
    for (uint32_t i = 1; i < cantidad; i++) cadena[i] = fat_leer(cadena[i - 1]);
}

static void escribir_contenido(char* nombre, uint32_t* cadena, uint32_t cantidad, void* contenido, uint32_t tamanio)
{
    for (uint32_t i = 0; i < cantidad; i++) {
        uint32_t desplazamiento = i * tam_bloque;
        bloque_escribir(nombre, cadena[i], contenido + desplazamiento, minimo(tam_bloque, tamanio - desplazamiento));
    }
}

static void enlazar_cadena(uint32_t* cadena, uint32_t cantidad)
{
    for (uint32_t i = 0; i < cantidad; i++) {
        fat_escribir(cadena[i], i + 1 < cantidad ? cadena[i + 1] : FAT_FIN);
        bitarray_set_bit(bitmap_bloques, cadena[i]);
    }
}

static void liberar_bloques(uint32_t* bloques, uint32_t cantidad)
{
    for (uint32_t i = 0; i < cantidad; i++) {
        fat_escribir(bloques[i], FAT_LIBRE);
        bitarray_clean_bit(bitmap_bloques, bloques[i]);
    }
}


/* ===== OPERACIONES ===== */

/* GUARDAR */
t_resultado_fs fs_guardar_checkpoint(char* nombre, void* contenido, uint32_t tamanio)
{
    if (!nombre_valido(nombre)) return FS_NOMBRE_INVALIDO;

    pthread_mutex_lock(&mutex_fs);

    int libre;
    int indice = buscar_entrada(nombre, &libre);
    if (indice == -1 && libre == -1) {
        log_error(logger, "## ERROR - Directorio lleno al intentar guardar: %s", nombre);
        pthread_mutex_unlock(&mutex_fs);
        return FS_DIRECTORIO_LLENO;
    }

    t_entrada_directorio actual = { 0 };
    if (indice != -1) actual = directorio[indice];

    uint32_t bloques_actuales = indice != -1 ? bloques_necesarios(actual.tamanio) : 0;
    uint32_t bloques_nuevos   = bloques_necesarios(tamanio);
    uint32_t* cadena = malloc(sizeof(uint32_t) * (bloques_actuales > bloques_nuevos ? bloques_actuales : bloques_nuevos));

    if (bloques_nuevos > bloques_actuales
        && !buscar_bloques_libres(bloques_nuevos - bloques_actuales, cadena + bloques_actuales)) {
        log_error(logger, "## ERROR - Falta de espacio en FAT al intentar guardar: %s", nombre);
        free(cadena);
        pthread_mutex_unlock(&mutex_fs);
        return FS_SIN_ESPACIO;
    }
    if (bloques_actuales > 0) leer_cadena(&actual, cadena, bloques_actuales);

    escribir_contenido(nombre, cadena, bloques_nuevos, contenido, tamanio);
    enlazar_cadena(cadena, bloques_nuevos);

    t_entrada_directorio nueva = { .estado = ENTRADA_OCUPADA, .tamanio = tamanio, .primer_bloque = cadena[0] };
    strncpy(nueva.nombre, nombre, TAM_NOMBRE_CHECKPOINT - 1);
    escribir_entrada(indice != -1 ? indice : libre, &nueva);

    if (bloques_actuales > bloques_nuevos) {
        liberar_bloques(cadena + bloques_nuevos, bloques_actuales - bloques_nuevos);
    }

    free(cadena);
    pthread_mutex_unlock(&mutex_fs);
    return FS_OK;
}

/* CARGAR */
t_resultado_fs fs_cargar_checkpoint(char* nombre, uint32_t limite, void** contenido, uint32_t* tamanio)
{
    pthread_mutex_lock(&mutex_fs);

    int libre;
    int indice = buscar_entrada(nombre, &libre);
    if (indice == -1) {
        pthread_mutex_unlock(&mutex_fs);
        return FS_NO_EXISTE;
    }

    t_entrada_directorio entrada = directorio[indice];
    *tamanio = minimo(entrada.tamanio, limite);
    *contenido = malloc(*tamanio);

    uint32_t numero_bloque = entrada.primer_bloque;
    for (uint32_t leidos = 0; leidos < *tamanio; leidos += tam_bloque) {
        if (leidos > 0) numero_bloque = fat_leer(numero_bloque);
        bloque_leer(nombre, numero_bloque, *contenido + leidos, minimo(tam_bloque, *tamanio - leidos));
    }

    pthread_mutex_unlock(&mutex_fs);
    return FS_OK;
}

/* ELIMINAR */
t_resultado_fs fs_eliminar_checkpoint(char* nombre)
{
    pthread_mutex_lock(&mutex_fs);

    int libre;
    int indice = buscar_entrada(nombre, &libre);
    if (indice == -1) {
        pthread_mutex_unlock(&mutex_fs);
        return FS_NO_EXISTE;
    }

    t_entrada_directorio entrada = directorio[indice];
    uint32_t cantidad = bloques_necesarios(entrada.tamanio);
    uint32_t* cadena = malloc(sizeof(uint32_t) * cantidad);
    leer_cadena(&entrada, cadena, cantidad);

    escribir_entrada(indice, &(t_entrada_directorio){ 0 });
    liberar_bloques(cadena, cantidad);

    free(cadena);
    pthread_mutex_unlock(&mutex_fs);
    return FS_OK;
}


/* ===== SUPERBLOQUE ===== */

static void superbloque_escribir(void)
{
    void* inicio = bloque(0);
    uint32_t desplazamiento = 0;

    memcpy(inicio + desplazamiento, FIRMA, TAM_FIRMA);
    desplazamiento += TAM_FIRMA;
    memcpy(inicio + desplazamiento, &tam_bloque, sizeof(uint32_t));
    desplazamiento += sizeof(uint32_t);
    memcpy(inicio + desplazamiento, &cant_bloques, sizeof(uint32_t));
    desplazamiento += sizeof(uint32_t);
    memcpy(inicio + desplazamiento, &bloques_directorio, sizeof(uint32_t));
}

static void superbloque_leer(t_superbloque* superbloque)
{
    void* inicio = bloque(0);
    uint32_t desplazamiento = 0;

    memcpy(superbloque->firma, inicio + desplazamiento, TAM_FIRMA);
    superbloque->firma[TAM_FIRMA] = '\0';
    desplazamiento += TAM_FIRMA;
    memcpy(&superbloque->tam_bloque, inicio + desplazamiento, sizeof(uint32_t));
    desplazamiento += sizeof(uint32_t);
    memcpy(&superbloque->cant_bloques, inicio + desplazamiento, sizeof(uint32_t));
    desplazamiento += sizeof(uint32_t);
    memcpy(&superbloque->bloques_directorio, inicio + desplazamiento, sizeof(uint32_t));
}

static bool superbloque_coincide_con_config(void)
{
    t_superbloque superbloque;
    superbloque_leer(&superbloque);

    return strcmp(superbloque.firma, FIRMA) == 0
        && superbloque.tam_bloque == tam_bloque
        && superbloque.cant_bloques == cant_bloques
        && superbloque.bloques_directorio == bloques_directorio;
}


/* ===== FORMATEO Y MONTAJE ===== */

static bool calcular_geometria(t_config_storage* config)
{
    tam_bloque         = config->tam_bloque;
    cant_bloques       = config->cant_bloques;
    bloques_directorio = config->bloques_directorio;
    retardo_acceso     = config->retardo_acceso_bloque;

    uint32_t bloques_fat = (cant_bloques * sizeof(uint32_t) + tam_bloque - 1) / tam_bloque;
    inicio_directorio   = 1 + bloques_fat;
    inicio_datos        = inicio_directorio + bloques_directorio;
    entradas_por_bloque = tam_bloque / sizeof(t_entrada_directorio);
    cant_entradas       = bloques_directorio * entradas_por_bloque;
    tamanio_volumen     = (size_t) cant_bloques * tam_bloque;

    if (cant_bloques >= FAT_RESERVADO || inicio_datos >= cant_bloques) {
        log_error(logger, "Geometría inválida: %u bloques no alcanzan para superbloque + %u de FAT + %u de directorio"
                  " o superan los 28 bits de la FAT", cant_bloques, bloques_fat, bloques_directorio);
        return false;
    }
    log_debug(logger, "Geometría: FAT en bloques 1-%u, directorio en %u-%u (%u entradas), datos en %u-%u",
              inicio_directorio - 1, inicio_directorio, inicio_datos - 1, cant_entradas, inicio_datos, cant_bloques - 1);
    return true;
}

static void formatear(void)
{
    memset(volumen, 0, tamanio_volumen);
    for (uint32_t i = 0; i < inicio_datos; i++) fat[i] = FAT_RESERVADO;
    superbloque_escribir();
    msync(volumen, tamanio_volumen, MS_SYNC);
}

static bool montar_volumen(char* path)
{
    archivo_volumen = fopen(path, "a+");
    if (archivo_volumen == NULL) {
        log_error(logger, "No se pudo abrir el volumen %s", path);
        return false;
    }

    fseek(archivo_volumen, 0, SEEK_END);
    long tamanio_archivo = ftell(archivo_volumen);
    bool es_nuevo = tamanio_archivo == 0;

    if (es_nuevo && ftruncate(fileno(archivo_volumen), tamanio_volumen) != 0) {
        log_error(logger, "No se pudo dimensionar el volumen %s", path);
        return false;
    }
    if (!es_nuevo && (size_t) tamanio_archivo != tamanio_volumen) {
        log_error(logger, "El volumen %s mide %ld bytes y la configuración pide %zu", path, tamanio_archivo, tamanio_volumen);
        return false;
    }

    volumen = mmap(NULL, tamanio_volumen, PROT_READ | PROT_WRITE, MAP_SHARED, fileno(archivo_volumen), 0);
    if (volumen == MAP_FAILED) {
        log_error(logger, "No se pudo mapear el volumen %s", path);
        return false;
    }
    fat        = bloque(1);
    directorio = bloque(inicio_directorio);

    if (es_nuevo) {
        formatear();
        log_info(logger, "Volumen FAT32_TRAIN formateado: %s", path);
        return true;
    }
    if (!superbloque_coincide_con_config()) {
        log_error(logger, "El volumen %s no es FAT32_TRAIN o no coincide con la configuración", path);
        return false;
    }
    log_info(logger, "Volumen FAT32_TRAIN montado: %s", path);
    return true;
}

bool fs_iniciar(t_config_storage* config)
{
    if (!calcular_geometria(config)) return false;

    mkdir(config->path_storage, 0775);
    char* separador = string_ends_with(config->path_storage, "/") ? "" : "/";
    char* path = string_from_format("%s%s%s", config->path_storage, separador, ARCHIVO_VOLUMEN);
    bool montado = montar_volumen(path);
    free(path);
    if (!montado) return false;

    bitmap_crear();
    return true;
}

void fs_destruir(void)
{
    munmap(volumen, tamanio_volumen);
    fclose(archivo_volumen);
    free(bitmap_bloques->bitarray);
    bitarray_destroy(bitmap_bloques);
}


/* ===== CONSULTAS ===== */

void fs_leer_superbloque(t_superbloque* superbloque)
{
    pthread_mutex_lock(&mutex_fs);
    esperar_acceso_bloque();
    superbloque_leer(superbloque);
    pthread_mutex_unlock(&mutex_fs);
}

t_entrada_directorio* fs_leer_directorio(uint32_t* cantidad)
{
    pthread_mutex_lock(&mutex_fs);
    t_entrada_directorio* copia = malloc(sizeof(t_entrada_directorio) * cant_entradas);
    for (uint32_t i = 0; i < bloques_directorio; i++) {
        esperar_acceso_bloque();
        memcpy((void*) copia + i * tam_bloque, bloque(inicio_directorio + i), tam_bloque);
    }
    *cantidad = cant_entradas;
    pthread_mutex_unlock(&mutex_fs);
    return copia;
}

char* fs_resultado_to_string(t_resultado_fs resultado)
{
    switch (resultado) {
        case FS_OK:               return "OK";
        case FS_NO_EXISTE:        return "el Checkpoint no existe";
        case FS_SIN_ESPACIO:      return "no hay bloques libres suficientes";
        case FS_DIRECTORIO_LLENO: return "el directorio está lleno";
        case FS_NOMBRE_INVALIDO:  return "nombre inválido (de 1 a 22 caracteres)";
        default:                  return "resultado desconocido";
    }
}

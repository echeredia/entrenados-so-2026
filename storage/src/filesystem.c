#include "filesystem.h"
#include "journal.h"
#include <sys/mman.h>
#include <sys/stat.h>
#include <commons/bitarray.h>
#include <commons/memory.h>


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
static bool     sincronizar_aplicacion;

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

static bool es_bloque_de_datos(uint32_t numero)
{
    return numero >= inicio_datos && numero < cant_bloques;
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
    if (valor == FAT_LIBRE) bitarray_clean_bit(bitmap_bloques, entrada);
    else bitarray_set_bit(bitmap_bloques, entrada);
    log_info(logger, "## Acceso FAT - Entrada: %u - Valor: 0x%08X", entrada, valor);
}

static void bloque_leer(char* nombre, uint32_t numero, void* destino, uint32_t bytes)
{
    esperar_acceso_bloque();
    memcpy(destino, bloque(numero), bytes);
    log_info(logger, "## Acceso Bloque - Checkpoint: %s - Bloque: %u", nombre, numero);
}

static void bloque_escribir(char* nombre, uint32_t numero, char* hexa, uint32_t bytes)
{
    uint8_t* destino = bloque(numero);

    esperar_acceso_bloque();
    for (uint32_t i = 0; i < bytes; i++) sscanf(hexa + 2 * i, "%2hhx", &destino[i]);
    memset(destino + bytes, 0, tam_bloque - bytes);
    log_info(logger, "## Acceso Bloque - Checkpoint: %s - Bloque: %u", nombre, numero);
}


/* ===== DIRECTORIO ===== */

static bool nombre_valido(char* nombre)
{
    return !string_is_empty(nombre) && strlen(nombre) < TAM_NOMBRE_CHECKPOINT && strchr(nombre, '\n') == NULL;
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

static uint32_t siguiente_en_cadena(uint32_t* cadena, uint32_t posicion, uint32_t largo)
{
    return posicion + 1 < largo ? cadena[posicion + 1] : FAT_FIN;
}


/* ===== MODIFICACIONES ===== */

/* DIRECTORIO */
static char* modificacion_directorio(uint32_t indice, t_entrada_directorio* entrada)
{
    if (entrada->estado == ENTRADA_LIBRE) return string_from_format("OP_DIR: Directorio %u - Libre", indice);
    return string_from_format("OP_DIR: Directorio %u - Tamaño %u - Bloque Inicial 0x%08X - Checkpoint: %s",
                              indice, entrada->tamanio, entrada->primer_bloque, entrada->nombre);
}

static bool aplicar_directorio(char* modificacion)
{
    uint32_t indice;
    int fin = 0;
    t_entrada_directorio entrada = { .estado = ENTRADA_OCUPADA };

    if (sscanf(modificacion, "OP_DIR: Directorio %u - Tamaño %u - Bloque Inicial 0x%X - Checkpoint: %22[^\n]",
               &indice, &entrada.tamanio, &entrada.primer_bloque, entrada.nombre) != 4) {
        if (sscanf(modificacion, "OP_DIR: Directorio %u - Libre%n", &indice, &fin) != 1 || fin == 0) return false;
        entrada = (t_entrada_directorio){ 0 };
    }
    if (indice >= cant_entradas) return false;

    escribir_entrada(indice, &entrada);
    return true;
}

/* FAT */
static char* modificacion_fat(uint32_t entrada, uint32_t valor)
{
    return string_from_format("OP_FAT: Entrada 0x%08X -> Valor 0x%08X", entrada, valor);
}

static bool aplicar_fat(char* modificacion)
{
    uint32_t entrada, valor;
    if (sscanf(modificacion, "OP_FAT: Entrada 0x%X -> Valor 0x%X", &entrada, &valor) != 2
        || !es_bloque_de_datos(entrada)) return false;

    fat_escribir(entrada, valor);
    return true;
}

/* BLOQUES DE DATOS */
static char* modificacion_bloque(uint32_t numero, void* contenido, uint32_t bytes)
{
    char* hexa = mem_hexstring_plain(contenido, bytes);
    char* modificacion = string_from_format("OP_WRITE: Bloque 0x%08X - Contenido: %s", numero, hexa);
    free(hexa);
    return modificacion;
}

static bool aplicar_bloque(char* nombre, char* modificacion)
{
    uint32_t numero;
    int inicio = 0;
    if (sscanf(modificacion, "OP_WRITE: Bloque 0x%X - Contenido: %n", &numero, &inicio) != 1 || inicio == 0) return false;

    char* hexa = modificacion + inicio;
    uint32_t bytes = strlen(hexa) / 2;
    if (!es_bloque_de_datos(numero) || bytes > tam_bloque) return false;

    bloque_escribir(nombre, numero, hexa, bytes);
    return true;
}

static void aplicar_modificacion(char* nombre, char* modificacion)
{
    if (!aplicar_directorio(modificacion) && !aplicar_fat(modificacion) && !aplicar_bloque(nombre, modificacion)) {
        log_warning(logger, "Modificación inválida en el journal: %s", modificacion);
    }
}


/* ===== ASIENTOS ===== */

static void anotar_cadena(t_list* asiento, uint32_t* cadena, uint32_t bloques_actuales, uint32_t bloques_nuevos)
{
    for (uint32_t i = 0; i < bloques_nuevos; i++) {
        uint32_t valor_nuevo    = siguiente_en_cadena(cadena, i, bloques_nuevos);
        uint32_t valor_anterior = i < bloques_actuales ? siguiente_en_cadena(cadena, i, bloques_actuales) : FAT_LIBRE;
        if (valor_nuevo != valor_anterior) list_add(asiento, modificacion_fat(cadena[i], valor_nuevo));
    }
    for (uint32_t i = bloques_nuevos; i < bloques_actuales; i++) list_add(asiento, modificacion_fat(cadena[i], FAT_LIBRE));
}

static void anotar_contenido(t_list* asiento, uint32_t* cadena, uint32_t cantidad, void* contenido, uint32_t tamanio)
{
    for (uint32_t i = 0; i < cantidad; i++) {
        uint32_t desplazamiento = i * tam_bloque;
        list_add(asiento, modificacion_bloque(cadena[i], contenido + desplazamiento,
                                              minimo(tam_bloque, tamanio - desplazamiento)));
    }
}

static void aplicar_asiento(char* nombre, t_list* modificaciones)
{
    for (int i = 0; i < list_size(modificaciones); i++) aplicar_modificacion(nombre, list_get(modificaciones, i));
    if (sincronizar_aplicacion) msync(volumen, tamanio_volumen, MS_SYNC);
}

static t_resultado_fs ejecutar_asiento(char* operacion, char* nombre, t_list* modificaciones)
{
    uint32_t id;
    if (!journal_asentar(operacion, nombre, modificaciones, &id)) return FS_ERROR_JOURNAL;

    aplicar_asiento(nombre, modificaciones);
    journal_marcar_aplicado(id);
    return FS_OK;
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

    t_entrada_directorio nueva = { .estado = ENTRADA_OCUPADA, .tamanio = tamanio, .primer_bloque = cadena[0] };
    strncpy(nueva.nombre, nombre, TAM_NOMBRE_CHECKPOINT - 1);

    t_list* asiento = list_create();
    list_add(asiento, modificacion_directorio(indice != -1 ? indice : libre, &nueva));
    anotar_cadena(asiento, cadena, bloques_actuales, bloques_nuevos);
    anotar_contenido(asiento, cadena, bloques_nuevos, contenido, tamanio);

    t_resultado_fs resultado = ejecutar_asiento("Guardar", nombre, asiento);

    list_destroy_and_destroy_elements(asiento, free);
    free(cadena);
    pthread_mutex_unlock(&mutex_fs);
    return resultado;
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
t_resultado_fs fs_eliminar_checkpoint(char* nombre, uint32_t* tamanio)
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

    t_list* asiento = list_create();
    list_add(asiento, modificacion_directorio(indice, &(t_entrada_directorio){ 0 }));
    anotar_cadena(asiento, cadena, cantidad, 0);

    t_resultado_fs resultado = ejecutar_asiento("Eliminar", nombre, asiento);
    *tamanio = entrada.tamanio;

    list_destroy_and_destroy_elements(asiento, free);
    free(cadena);
    pthread_mutex_unlock(&mutex_fs);
    return resultado;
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
    tam_bloque             = config->tam_bloque;
    cant_bloques           = config->cant_bloques;
    bloques_directorio     = config->bloques_directorio;
    retardo_acceso         = config->retardo_acceso_bloque;
    sincronizar_aplicacion = config->sincronizar_aplicacion;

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

static bool montar_volumen(char* path, bool* formateado)
{
    archivo_volumen = fopen(path, "a+");
    if (archivo_volumen == NULL) {
        log_error(logger, "No se pudo abrir el volumen %s", path);
        return false;
    }

    fseek(archivo_volumen, 0, SEEK_END);
    long tamanio_archivo = ftell(archivo_volumen);
    *formateado = tamanio_archivo == 0;

    if (*formateado && ftruncate(fileno(archivo_volumen), tamanio_volumen) != 0) {
        log_error(logger, "No se pudo dimensionar el volumen %s", path);
        return false;
    }
    if (!*formateado && (size_t) tamanio_archivo != tamanio_volumen) {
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

    if (*formateado) {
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
    char* path = string_from_format("%s%s", config->path_storage, ARCHIVO_VOLUMEN);
    bool formateado;
    bool montado = montar_volumen(path, &formateado);
    free(path);
    if (!montado) return false;

    bitmap_crear();
    if (!journal_iniciar(config, formateado)) return false;

    journal_recuperar(aplicar_asiento);
    return true;
}

void fs_destruir(void)
{
    journal_destruir();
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
        case FS_NOMBRE_INVALIDO:  return "nombre inválido (de 1 a 22 caracteres, en una sola línea)";
        case FS_ERROR_JOURNAL:    return "no se pudo grabar el journal en disco";
        default:                  return "resultado desconocido";
    }
}

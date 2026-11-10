#include "journal.h"
#include "filesystem.h"


/* ===== FORMATO DEL JOURNAL ===== */

#define ARCHIVO_JOURNAL "journal.txt"

typedef struct {
    uint32_t id;
    char*    nombre;
    t_list*  modificaciones;
    bool     commit;
    bool     applied;
} t_asiento;


/* ===== ESTADO DEL JOURNAL ===== */

static FILE*    archivo_journal = NULL;
static uint32_t proximo_asiento = 1;
static int      retardo_commit;
static bool     sincronizar_aplicacion;


/* ===== ESCRITURA ===== */

static void escribir_linea(char* linea)
{
    fwrite(linea, sizeof(char), strlen(linea), archivo_journal);
    fwrite("\n", sizeof(char), 1, archivo_journal);
}

static void escribir_marca(char* marca, uint32_t id)
{
    char* linea = string_from_format("%s %u", marca, id);
    escribir_linea(linea);
    free(linea);
}

static bool sincronizar(void)
{
    return fflush(archivo_journal) == 0 && fsync(fileno(archivo_journal)) == 0;
}


/* ===== ASIENTOS ===== */

static bool asiento_no_grabado(uint32_t id)
{
    log_error(logger, "No se pudo grabar en disco el asiento %u - no se aplica", id);
    return false;
}

bool journal_asentar(char* operacion, char* nombre, t_list* modificaciones, uint32_t* id)
{
    *id = proximo_asiento++;

    char* inicio = string_from_format("RECORD_STARTED: %u - %s %s", *id, operacion, nombre);
    escribir_linea(inicio);
    free(inicio);
    log_info(logger, "## Asiento iniciado: %u", *id);

    for (int i = 0; i < list_size(modificaciones); i++) {
        char* modificacion = list_get(modificaciones, i);
        escribir_linea(modificacion);
        log_info(logger, "## Asiento: %u - Modificacion: %s", *id, modificacion);
    }
    if (!sincronizar()) return asiento_no_grabado(*id);

    usleep(retardo_commit * 1000);
    escribir_marca("RECORD_COMMITED", *id);
    if (!sincronizar()) return asiento_no_grabado(*id);

    log_info(logger, "## Nueva marca en asiento: %u: - COMMIT", *id);
    return true;
}

void journal_marcar_aplicado(uint32_t id)
{
    escribir_marca("RECORD_APPLIED", id);
    if (sincronizar_aplicacion) sincronizar();
    log_info(logger, "## Nueva marca en asiento: %u: - APPLIED", id);
}


/* ===== LECTURA ===== */

static t_asiento* asiento_crear(uint32_t id, char* nombre)
{
    t_asiento* asiento = malloc(sizeof(t_asiento));
    asiento->id             = id;
    asiento->nombre         = string_duplicate(nombre);
    asiento->modificaciones = list_create();
    asiento->commit         = false;
    asiento->applied        = false;
    return asiento;
}

static void asiento_destruir(void* elemento)
{
    t_asiento* asiento = elemento;
    free(asiento->nombre);
    list_destroy_and_destroy_elements(asiento->modificaciones, free);
    free(asiento);
}

static t_asiento* buscar_asiento(t_list* asientos, t_asiento* actual, uint32_t id)
{
    if (actual != NULL && actual->id == id) return actual;
    for (int i = 0; i < list_size(asientos); i++) {
        t_asiento* asiento = list_get(asientos, i);
        if (asiento->id == id) return asiento;
    }
    return NULL;
}

static void leer_linea(t_list* asientos, t_asiento** actual, char* linea)
{
    uint32_t id;
    char nombre[TAM_NOMBRE_CHECKPOINT];

    if (sscanf(linea, "RECORD_STARTED: %u - %*s %22[^\n]", &id, nombre) == 2) {
        *actual = asiento_crear(id, nombre);
        list_add(asientos, *actual);
        if (id >= proximo_asiento) proximo_asiento = id + 1;
    } else if (sscanf(linea, "RECORD_COMMITED %u", &id) == 1) {
        t_asiento* asiento = buscar_asiento(asientos, *actual, id);
        if (asiento != NULL) asiento->commit = true;
    } else if (sscanf(linea, "RECORD_APPLIED %u", &id) == 1) {
        t_asiento* asiento = buscar_asiento(asientos, *actual, id);
        if (asiento != NULL) {
            asiento->applied = true;
            list_clean_and_destroy_elements(asiento->modificaciones, free);
        }
    } else if (*actual != NULL) {
        list_add((*actual)->modificaciones, string_duplicate(linea));
    }
}

static t_list* leer_asientos(void)
{
    t_list* asientos = list_create();
    t_asiento* actual = NULL;
    char* linea = NULL;
    size_t capacidad = 0;
    ssize_t largo;
    long fin_ultima_linea = 0;

    rewind(archivo_journal);
    while ((largo = getline(&linea, &capacidad, archivo_journal)) > 0 && linea[largo - 1] == '\n') {
        linea[largo - 1] = '\0';
        leer_linea(asientos, &actual, linea);
        fin_ultima_linea = ftell(archivo_journal);
    }
    free(linea);

    fseek(archivo_journal, 0, SEEK_END);
    if (ftell(archivo_journal) > fin_ultima_linea && ftruncate(fileno(archivo_journal), fin_ultima_linea) == 0) {
        log_warning(logger, "Se descartó la última línea del journal: quedó cortada por una caída");
        fseek(archivo_journal, 0, SEEK_END);
    }
    return asientos;
}


/* ===== RECUPERACIÓN ===== */

void journal_recuperar(void (*aplicar_asiento)(char* nombre, t_list* modificaciones))
{
    t_list* asientos = leer_asientos();

    for (int i = 0; i < list_size(asientos); i++) {
        t_asiento* asiento = list_get(asientos, i);
        bool reaplicar = asiento->commit && !asiento->applied;

        if (reaplicar) {
            aplicar_asiento(asiento->nombre, asiento->modificaciones);
            journal_marcar_aplicado(asiento->id);
        }
        log_info(logger, "## Recuperación - Asiento: %u - %s", asiento->id, reaplicar ? "APLICADO" : "DESCARTADO");
    }
    list_destroy_and_destroy_elements(asientos, asiento_destruir);
}


/* ===== INICIO Y FIN ===== */

bool journal_iniciar(t_config_storage* config, bool vaciar)
{
    retardo_commit         = config->retardo_commit;
    sincronizar_aplicacion = config->sincronizar_aplicacion;

    char* path = string_from_format("%s%s", config->path_storage, ARCHIVO_JOURNAL);
    archivo_journal = fopen(path, "a+");
    bool abierto = archivo_journal != NULL && (!vaciar || ftruncate(fileno(archivo_journal), 0) == 0);

    if (abierto) log_info(logger, "Journal abierto: %s", path);
    else log_error(logger, "No se pudo abrir el journal %s", path);
    free(path);
    return abierto;
}

void journal_destruir(void)
{
    if (archivo_journal != NULL) fclose(archivo_journal);
}

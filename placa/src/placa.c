#include "placa.h"
#include "utils_placa.h"
#include <strings.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <commons/collections/dictionary.h>
#include <readline/readline.h>

static const char* CLAVES_OBLIGATORIAS[] = {
    "PUERTO_ESCUCHA",
    "LOG_LEVEL",
    "TAM_MEMORIA",
    "TAM_PAGINA",
    "RETARDO_MEMORIA",
    "ALGORITMO_REEMPLAZO",
    "PATH_INSTRUCCIONES",
    "PATH_OFFLOAD",
    "TAM_OFFLOAD",
    "RETARDO_OFFLOAD"
};
static const int CANTIDAD_CLAVES_OBLIGATORIAS =
    sizeof(CLAVES_OBLIGATORIAS) / sizeof(CLAVES_OBLIGATORIAS[0]);

static bool validar_claves(t_config* config)
{
    for (int i = 0; i < CANTIDAD_CLAVES_OBLIGATORIAS; i++) {
        if (!config_has_property(config, (char*) CLAVES_OBLIGATORIAS[i])) {
            log_error(logger, "Falta la clave de configuración obligatoria: %s",
                      CLAVES_OBLIGATORIAS[i]);
            return false;
        }
    }
    return true;
}

static bool es_potencia_de_dos(uint32_t n)
{
    return n > 0 && (n & (n - 1)) == 0;
}

static bool validar_tamanios(t_config_placa* cfg)
{
    if (!es_potencia_de_dos(cfg->tam_pagina)) {
        log_error(logger, "TAM_PAGINA debe ser una potencia de 2 mayor a 0 (es %u)", cfg->tam_pagina);
        return false;
    }
    if (!es_potencia_de_dos(cfg->tam_memoria)) {
        log_error(logger, "TAM_MEMORIA debe ser una potencia de 2 mayor a 0 (es %u)", cfg->tam_memoria);
        return false;
    }
    if (cfg->tam_memoria < cfg->tam_pagina) {
        log_error(logger, "TAM_MEMORIA (%u) no puede ser menor a TAM_PAGINA (%u)",
                  cfg->tam_memoria, cfg->tam_pagina);
        return false;
    }
    if (cfg->tam_offload < cfg->tam_pagina) {
        log_error(logger, "TAM_OFFLOAD (%u) no puede ser menor a TAM_PAGINA (%u): "
                          "no entraría ni una página",
                  cfg->tam_offload, cfg->tam_pagina);
        return false;
    }
    if (cfg->tam_offload % cfg->tam_pagina != 0) {
        log_warning(logger, "TAM_OFFLOAD (%u) no es múltiplo de TAM_PAGINA (%u): "
                            "se van a desperdiciar los últimos %u bytes del Offload",
                    cfg->tam_offload, cfg->tam_pagina, cfg->tam_offload % cfg->tam_pagina);
    }
    return true;
}

static bool parsear_log_level(char* valor, t_log_level* destino)
{
    t_log_level nivel = log_level_from_string(valor);
    if ((int) nivel < 0) {
        log_error(logger, "LOG_LEVEL inválido: \"%s\" (valores posibles: TRACE, DEBUG, "
                          "INFO, WARNING, ERROR)", valor);
        return false;
    }
    *destino = nivel;
    return true;
}

static bool parsear_algoritmo(char* valor, t_algoritmo_reemplazo* destino)
{
    if (strcasecmp(valor, "LRU") == 0) {
        *destino = REEMPLAZO_LRU;
        return true;
    }
    if (strcasecmp(valor, "CLOCK-M") == 0) {
        *destino = REEMPLAZO_CLOCK_M;
        return true;
    }
    log_error(logger, "ALGORITMO_REEMPLAZO inválido: \"%s\" (valores posibles: LRU, CLOCK-M)", valor);
    return false;
}

t_config_placa* config_placa_cargar(char* path_archivo)
{
    t_config* config = config_create(path_archivo);
    if (config == NULL) {
        log_error(logger, "No se pudo abrir el archivo de configuración: %s", path_archivo);
        return NULL;
    }

    if (!validar_claves(config)) {
        config_destroy(config);
        return NULL;
    }

    t_config_placa* cfg = malloc(sizeof(t_config_placa));
    cfg->puerto_escucha     = string_duplicate(config_get_string_value(config, "PUERTO_ESCUCHA"));
    cfg->tam_memoria        = (uint32_t) config_get_int_value(config, "TAM_MEMORIA");
    cfg->tam_pagina         = (uint32_t) config_get_int_value(config, "TAM_PAGINA");
    cfg->retardo_memoria    = (uint32_t) config_get_int_value(config, "RETARDO_MEMORIA");
    cfg->path_instrucciones = string_duplicate(config_get_string_value(config, "PATH_INSTRUCCIONES"));
    cfg->path_offload       = string_duplicate(config_get_string_value(config, "PATH_OFFLOAD"));
    cfg->tam_offload        = (uint32_t) config_get_int_value(config, "TAM_OFFLOAD");
    cfg->retardo_offload    = (uint32_t) config_get_int_value(config, "RETARDO_OFFLOAD");

    bool ok = parsear_log_level(config_get_string_value(config, "LOG_LEVEL"),
                                &cfg->log_level)
              && parsear_algoritmo(config_get_string_value(config, "ALGORITMO_REEMPLAZO"),
                                   &cfg->algoritmo_reemplazo)
              && validar_tamanios(cfg);

    config_destroy(config);

    if (!ok) {
        config_placa_destruir(cfg);
        return NULL;
    }
    return cfg;
}

void config_placa_destruir(t_config_placa* cfg)
{
    if (cfg == NULL) return;
    free(cfg->puerto_escucha);
    free(cfg->path_instrucciones);
    free(cfg->path_offload);
    free(cfg);
}

static t_algoritmo_reemplazo algoritmo_actual;

static uint64_t contador_logico;

static int mano;

void reemplazo_inicializar(t_algoritmo_reemplazo algoritmo)
{
    algoritmo_actual = algoritmo;
    contador_logico  = 0;
    mano             = 0;
}

char* reemplazo_algoritmo_to_string(t_algoritmo_reemplazo algoritmo)
{
    return algoritmo == REEMPLAZO_LRU ? "LRU" : "CLOCK-M";
}

void reemplazo_notificar_acceso(t_marco* marcos, int nro_marco, bool fue_escritura)
{
    marcos[nro_marco].bit_uso       = true;
    marcos[nro_marco].ultimo_acceso = ++contador_logico;
    if (fue_escritura) {
        marcos[nro_marco].bit_modificado = true;
    }
}

static bool es_candidato(t_marco* marco)
{
    return marco->ocupado && !marco->lockeada;
}

static int lru_elegir(t_marco* marcos, int cantidad_marcos)
{
    int victima = -1;
    for (int i = 0; i < cantidad_marcos; i++) {
        if (!es_candidato(&marcos[i])) continue;
        if (victima < 0 || marcos[i].ultimo_acceso < marcos[victima].ultimo_acceso) {
            victima = i;
        }
    }
    return victima;
}

static int clock_m_elegir(t_marco* marcos, int cantidad_marcos)
{
    for (int iteracion = 0; iteracion < 2; iteracion++) {
        for (int i = 0; i < cantidad_marcos; i++) {
            int m = (mano + i) % cantidad_marcos;
            if (!es_candidato(&marcos[m])) continue;
            if (!marcos[m].bit_uso && !marcos[m].bit_modificado) {
                mano = (m + 1) % cantidad_marcos;
                return m;
            }
        }

        for (int i = 0; i < cantidad_marcos; i++) {
            int m = (mano + i) % cantidad_marcos;
            if (!es_candidato(&marcos[m])) continue;
            if (!marcos[m].bit_uso) {
                mano = (m + 1) % cantidad_marcos;
                return m;
            }
            marcos[m].bit_uso = false;
        }
    }
    return -1;
}

int reemplazo_elegir_victima(t_marco* marcos, int cantidad_marcos)
{
    int victima = algoritmo_actual == REEMPLAZO_LRU
                      ? lru_elegir(marcos, cantidad_marcos)
                      : clock_m_elegir(marcos, cantidad_marcos);

    if (victima < 0) {
        log_warning(logger, "No hay marco víctima disponible: todos los marcos ocupados "
                            "están lockeados");
    }
    return victima;
}

static int             fd_offload = -1;
static char*           path_archivo;
static uint32_t        tam_slot;
static uint32_t        cantidad_slots;
static uint32_t        slots_en_uso;
static bool*           slot_ocupado;
static uint32_t        retardo_offload_ms;

static pthread_mutex_t mutex_offload = PTHREAD_MUTEX_INITIALIZER;

static void aplicar_retardo_offload(void)
{
    if (retardo_offload_ms > 0) {
        usleep(retardo_offload_ms * 1000);
    }
}

int offload_inicializar(char* path, uint32_t tam_offload, uint32_t tam_pagina, uint32_t retardo_ms)
{
    fd_offload = open(path, O_RDWR | O_CREAT | O_TRUNC, S_IRUSR | S_IWUSR);
    if (fd_offload < 0) {
        log_error(logger, "No se pudo abrir el archivo de Offload: %s", path);
        return -1;
    }

    if (ftruncate(fd_offload, (off_t) tam_offload) < 0) {
        log_error(logger, "No se pudo dimensionar el archivo de Offload a %u bytes", tam_offload);
        close(fd_offload);
        fd_offload = -1;
        return -1;
    }

    path_archivo       = string_duplicate(path);
    tam_slot           = tam_pagina;
    cantidad_slots     = tam_offload / tam_pagina;
    slots_en_uso       = 0;
    slot_ocupado       = calloc(cantidad_slots, sizeof(bool));
    retardo_offload_ms = retardo_ms;

    log_info(logger, "Offload inicializado en %s - %u bytes - %u slots de %u bytes",
             path, tam_offload, cantidad_slots, tam_slot);
    return 0;
}

int offload_reservar_slot(void)
{
    pthread_mutex_lock(&mutex_offload);
    int slot = -1;
    for (uint32_t i = 0; i < cantidad_slots; i++) {
        if (!slot_ocupado[i]) {
            slot_ocupado[i] = true;
            slots_en_uso++;
            slot = (int) i;
            break;
        }
    }
    pthread_mutex_unlock(&mutex_offload);
    return slot;
}

void offload_liberar_slot(uint32_t slot)
{
    pthread_mutex_lock(&mutex_offload);
    if (slot < cantidad_slots && slot_ocupado[slot]) {
        slot_ocupado[slot] = false;
        slots_en_uso--;
    }
    pthread_mutex_unlock(&mutex_offload);
}

int offload_escribir(uint32_t slot, void* contenido)
{
    if (slot >= cantidad_slots) {
        log_error(logger, "Offload: slot %u fuera de rango (hay %u)", slot, cantidad_slots);
        return -1;
    }

    pthread_mutex_lock(&mutex_offload);
    aplicar_retardo_offload();
    ssize_t escritos = pwrite(fd_offload, contenido, tam_slot, (off_t) slot * tam_slot);
    pthread_mutex_unlock(&mutex_offload);

    if (escritos != (ssize_t) tam_slot) {
        log_error(logger, "Offload: error escribiendo el slot %u", slot);
        return -1;
    }
    return 0;
}

int offload_leer(uint32_t slot, void* destino)
{
    if (slot >= cantidad_slots) {
        log_error(logger, "Offload: slot %u fuera de rango (hay %u)", slot, cantidad_slots);
        return -1;
    }

    pthread_mutex_lock(&mutex_offload);
    aplicar_retardo_offload();
    ssize_t leidos = pread(fd_offload, destino, tam_slot, (off_t) slot * tam_slot);
    pthread_mutex_unlock(&mutex_offload);

    if (leidos != (ssize_t) tam_slot) {
        log_error(logger, "Offload: error leyendo el slot %u", slot);
        return -1;
    }
    return 0;
}

uint32_t offload_slots_totales(void)
{
    return cantidad_slots;
}

uint32_t offload_slots_ocupados(void)
{
    pthread_mutex_lock(&mutex_offload);
    uint32_t ocupados = slots_en_uso;
    pthread_mutex_unlock(&mutex_offload);
    return ocupados;
}

void offload_destruir(void)
{
    pthread_mutex_lock(&mutex_offload);
    if (fd_offload >= 0) {
        close(fd_offload);
        fd_offload = -1;
    }
    free(slot_ocupado);
    slot_ocupado = NULL;
    free(path_archivo);
    path_archivo = NULL;
    cantidad_slots = 0;
    slots_en_uso = 0;
    pthread_mutex_unlock(&mutex_offload);
}

typedef struct {
    uint32_t jid;
    t_list*  instrucciones;
} t_job;

static t_dictionary*   jobs_por_id;
static pthread_mutex_t mutex_jobs = PTHREAD_MUTEX_INITIALIZER;
static char*           path_instrucciones_base;

static void jid_a_key(uint32_t jid, char* key_out)
{
    snprintf(key_out, 16, "%u", jid);
}

static char* armar_path_instrucciones(char* nombre_archivo_relativo)
{
    // Las pruebas del checkpoint 2 pasan el Job inicial con ruta absoluta
    if (nombre_archivo_relativo[0] == '/') {
        return string_duplicate(nombre_archivo_relativo);
    }
    if (string_ends_with(path_instrucciones_base, "/")) {
        return string_from_format("%s%s", path_instrucciones_base, nombre_archivo_relativo);
    }
    return string_from_format("%s/%s", path_instrucciones_base, nombre_archivo_relativo);
}

static void destruir_job(void* elemento)
{
    t_job* job = (t_job*) elemento;
    list_destroy_and_destroy_elements(job->instrucciones, free);
    free(job);
}

void jobs_inicializar(char* path_instrucciones_base_param)
{
    path_instrucciones_base = string_duplicate(path_instrucciones_base_param);
    jobs_por_id = dictionary_create();
}

int jobs_crear(uint32_t jid, char* nombre_archivo_relativo)
{
    char* path = armar_path_instrucciones(nombre_archivo_relativo);
    FILE* archivo = fopen(path, "r");
    if (archivo == NULL) {
        log_error(logger, "No se pudo abrir el archivo de pseudocódigo del JID %u: %s", jid, path);
        free(path);
        return -1;
    }
    free(path);

    t_list* instrucciones = list_create();
    char* linea = NULL;
    size_t capacidad = 0;
    while (getline(&linea, &capacidad, archivo) != -1) {
        linea[strcspn(linea, "\r\n")] = '\0';
        list_add(instrucciones, string_duplicate(linea));
    }
    free(linea);
    fclose(archivo);

    t_job* job = malloc(sizeof(t_job));
    job->jid = jid;
    job->instrucciones = instrucciones;

    char key[16];
    jid_a_key(jid, key);

    pthread_mutex_lock(&mutex_jobs);

    if (dictionary_has_key(jobs_por_id, key)) {
        log_warning(logger, "El JID %u ya estaba registrado: se reemplazan sus instrucciones", jid);
        dictionary_remove_and_destroy(jobs_por_id, key, destruir_job);
    }
    dictionary_put(jobs_por_id, key, job);
    pthread_mutex_unlock(&mutex_jobs);

    log_info(logger, "## JID: %u - Job Creado", jid);
    return 0;
}

char* jobs_obtener_instruccion(uint32_t jid, uint32_t pc)
{
    char key[16];
    jid_a_key(jid, key);

    pthread_mutex_lock(&mutex_jobs);
    t_job* job = dictionary_get(jobs_por_id, key);
    if (job == NULL) {
        pthread_mutex_unlock(&mutex_jobs);
        log_error(logger, "Se pidió una instrucción del JID %u, que no está registrado", jid);
        return NULL;
    }
    if (pc >= (uint32_t) list_size(job->instrucciones)) {
        int cantidad = list_size(job->instrucciones);
        pthread_mutex_unlock(&mutex_jobs);
        log_error(logger, "PC %u fuera de rango para el JID %u (tiene %d instrucciones)",
                  pc, jid, cantidad);
        return NULL;
    }
    char* linea = string_duplicate(list_get(job->instrucciones, (int) pc));
    pthread_mutex_unlock(&mutex_jobs);

    log_info(logger, "## JID: %u - Obtener instrucción: %u - Instrucción: %s", jid, pc, linea);
    return linea;
}

bool jobs_existe(uint32_t jid)
{
    char key[16];
    jid_a_key(jid, key);

    pthread_mutex_lock(&mutex_jobs);
    bool existe = dictionary_has_key(jobs_por_id, key);
    pthread_mutex_unlock(&mutex_jobs);
    return existe;
}

void jobs_finalizar(uint32_t jid)
{
    char key[16];
    jid_a_key(jid, key);

    pthread_mutex_lock(&mutex_jobs);
    if (dictionary_has_key(jobs_por_id, key)) {
        dictionary_remove_and_destroy(jobs_por_id, key, destruir_job);
    }
    pthread_mutex_unlock(&mutex_jobs);
}

void jobs_destruir(void)
{
    pthread_mutex_lock(&mutex_jobs);
    if (jobs_por_id != NULL) {
        dictionary_destroy_and_destroy_elements(jobs_por_id, destruir_job);
        jobs_por_id = NULL;
    }
    free(path_instrucciones_base);
    path_instrucciones_base = NULL;
    pthread_mutex_unlock(&mutex_jobs);
}

typedef struct {
    uint32_t nro_pagina;
    bool     asignada;
    bool     residente;
    int      marco;
    uint32_t slot_offload;
    bool     respaldada;
} t_pagina;

typedef struct {
    uint32_t dir_logica;
    uint32_t tamanio;
    uint32_t primera_pagina;
    uint32_t cant_paginas;
} t_asignacion;

typedef struct {
    uint32_t jid;
    t_list*  paginas;
    t_list*  asignaciones;
} t_tabla_paginas;

static void*           memoria_fisica;
static t_marco*        marcos;
static uint32_t        cantidad_marcos;
static uint32_t        tam_memoria_total;
static uint32_t        tam_pagina_actual;
static uint32_t        retardo_memoria_ms;
static t_algoritmo_reemplazo algoritmo_configurado;

static t_list*         tablas_de_paginas;

static pthread_mutex_t mutex_memoria = PTHREAD_MUTEX_INITIALIZER;

static void aplicar_retardo_memoria(void)
{
    if (retardo_memoria_ms > 0) {
        usleep(retardo_memoria_ms * 1000);
    }
}

static t_tabla_paginas* buscar_tabla(uint32_t jid)
{
    for (int i = 0; i < list_size(tablas_de_paginas); i++) {
        t_tabla_paginas* tabla = list_get(tablas_de_paginas, i);
        if (tabla->jid == jid) return tabla;
    }
    return NULL;
}

static t_pagina* buscar_pagina(t_tabla_paginas* tabla, uint32_t nro_pagina)
{
    if (nro_pagina >= (uint32_t) list_size(tabla->paginas)) return NULL;
    t_pagina* pagina = list_get(tabla->paginas, (int) nro_pagina);
    return pagina->asignada ? pagina : NULL;
}

static void marcar_marco_libre(uint32_t nro_marco)
{
    memset(&marcos[nro_marco], 0, sizeof(t_marco));
}

static int buscar_marco_libre(void)
{
    for (uint32_t i = 0; i < cantidad_marcos; i++) {
        if (!marcos[i].ocupado) return (int) i;
    }
    return -1;
}

static void* direccion_del_marco(uint32_t nro_marco)
{
    return memoria_fisica + (size_t) nro_marco * tam_pagina_actual;
}

int memoria_inicializar(uint32_t tam_memoria, uint32_t tam_pagina,
                        uint32_t retardo_ms, t_algoritmo_reemplazo algoritmo)
{
    memoria_fisica = calloc(1, tam_memoria);
    if (memoria_fisica == NULL) {
        log_error(logger, "No se pudo reservar la memoria de datos (%u bytes)", tam_memoria);
        return -1;
    }

    tam_memoria_total  = tam_memoria;
    tam_pagina_actual  = tam_pagina;
    retardo_memoria_ms = retardo_ms;
    algoritmo_configurado = algoritmo;
    cantidad_marcos    = tam_memoria / tam_pagina;
    marcos             = calloc(cantidad_marcos, sizeof(t_marco));
    tablas_de_paginas  = list_create();

    reemplazo_inicializar(algoritmo);

    log_info(logger, "Memoria de usuario inicializada - %u bytes - %u marcos de %u bytes - "
                     "algoritmo de reemplazo: %s",
             tam_memoria, cantidad_marcos, tam_pagina,
             reemplazo_algoritmo_to_string(algoritmo));
    return 0;
}

static void destruir_tabla(void* elemento)
{
    t_tabla_paginas* tabla = (t_tabla_paginas*) elemento;
    list_destroy_and_destroy_elements(tabla->paginas, free);
    list_destroy_and_destroy_elements(tabla->asignaciones, free);
    free(tabla);
}

void memoria_destruir(void)
{
    pthread_mutex_lock(&mutex_memoria);
    if (tablas_de_paginas != NULL) {
        list_destroy_and_destroy_elements(tablas_de_paginas, destruir_tabla);
        tablas_de_paginas = NULL;
    }
    free(marcos);
    marcos = NULL;
    free(memoria_fisica);
    memoria_fisica = NULL;
    cantidad_marcos = 0;
    pthread_mutex_unlock(&mutex_memoria);
}

uint32_t memoria_tam_pagina(void)
{
    return tam_pagina_actual;
}

int memoria_crear_job(uint32_t jid)
{
    pthread_mutex_lock(&mutex_memoria);

    if (buscar_tabla(jid) != NULL) {
        pthread_mutex_unlock(&mutex_memoria);
        log_warning(logger, "El JID %u ya tenía tabla de páginas: se reutiliza la existente", jid);
        return 0;
    }

    t_tabla_paginas* tabla = malloc(sizeof(t_tabla_paginas));
    tabla->jid          = jid;
    tabla->paginas      = list_create();
    tabla->asignaciones = list_create();
    list_add(tablas_de_paginas, tabla);

    pthread_mutex_unlock(&mutex_memoria);
    return 0;
}

int memoria_asignar(uint32_t jid, uint32_t tamanio, uint32_t* dir_logica_out)
{
    aplicar_retardo_memoria();

    if (tamanio == 0) {
        log_error(logger, "JID %u: no se puede asignar un espacio de 0 bytes", jid);
        return -1;
    }

    pthread_mutex_lock(&mutex_memoria);

    t_tabla_paginas* tabla = buscar_tabla(jid);
    if (tabla == NULL) {
        pthread_mutex_unlock(&mutex_memoria);
        log_error(logger, "JID %u: se pidió asignar espacio para un Job que no existe", jid);
        return -1;
    }

    uint32_t primera_pagina = (uint32_t) list_size(tabla->paginas);
    uint32_t dir_logica     = primera_pagina * tam_pagina_actual;
    uint32_t cant_paginas   = (tamanio + tam_pagina_actual - 1) / tam_pagina_actual;

    t_list* paginas_nuevas = list_create();
    bool hay_lugar = true;

    for (uint32_t i = 0; i < cant_paginas; i++) {
        int slot = offload_reservar_slot();
        if (slot < 0) {
            hay_lugar = false;
            break;
        }
        t_pagina* pagina = malloc(sizeof(t_pagina));
        pagina->nro_pagina   = primera_pagina + i;
        pagina->asignada     = true;
        pagina->residente    = false;
        pagina->marco        = -1;
        pagina->slot_offload = (uint32_t) slot;
        pagina->respaldada   = false;
        list_add(paginas_nuevas, pagina);
    }

    if (!hay_lugar) {
        for (int i = 0; i < list_size(paginas_nuevas); i++) {
            t_pagina* pagina = list_get(paginas_nuevas, i);
            offload_liberar_slot(pagina->slot_offload);
        }
        list_destroy_and_destroy_elements(paginas_nuevas, free);
        pthread_mutex_unlock(&mutex_memoria);
        log_error(logger, "JID %u: no hay espacio en el Offload para asignar %u bytes "
                          "(%u páginas). Se debe finalizar el Job",
                  jid, tamanio, cant_paginas);
        return -1;
    }

    list_add_all(tabla->paginas, paginas_nuevas);
    list_destroy(paginas_nuevas);

    t_asignacion* asignacion = malloc(sizeof(t_asignacion));
    asignacion->dir_logica     = dir_logica;
    asignacion->tamanio        = tamanio;
    asignacion->primera_pagina = primera_pagina;
    asignacion->cant_paginas   = cant_paginas;
    list_add(tabla->asignaciones, asignacion);

    pthread_mutex_unlock(&mutex_memoria);

    log_info(logger, "## JID: %u - Asignación - Dirección Lógica: %u - Tamaño: %u",
             jid, dir_logica, tamanio);
    *dir_logica_out = dir_logica;
    return 0;
}

int memoria_liberar(uint32_t jid, uint32_t dir_logica)
{
    aplicar_retardo_memoria();

    pthread_mutex_lock(&mutex_memoria);

    t_tabla_paginas* tabla = buscar_tabla(jid);
    if (tabla == NULL) {
        pthread_mutex_unlock(&mutex_memoria);
        log_error(logger, "JID %u: se pidió liberar espacio de un Job que no existe", jid);
        return -1;
    }

    int indice = -1;
    t_asignacion* asignacion = NULL;
    for (int i = 0; i < list_size(tabla->asignaciones); i++) {
        t_asignacion* candidata = list_get(tabla->asignaciones, i);
        if (candidata->dir_logica == dir_logica) {
            indice = i;
            asignacion = candidata;
            break;
        }
    }

    if (asignacion == NULL) {
        pthread_mutex_unlock(&mutex_memoria);
        log_error(logger, "JID %u: no hay una asignación vigente que empiece en la "
                          "dirección lógica %u",
                  jid, dir_logica);
        return -1;
    }

    uint32_t tamanio = asignacion->tamanio;

    for (uint32_t i = 0; i < asignacion->cant_paginas; i++) {
        t_pagina* pagina = list_get(tabla->paginas, (int) (asignacion->primera_pagina + i));
        if (pagina->residente) {
            marcar_marco_libre((uint32_t) pagina->marco);
        }
        offload_liberar_slot(pagina->slot_offload);
        pagina->asignada   = false;
        pagina->residente  = false;
        pagina->marco      = -1;
        pagina->respaldada = false;
    }

    list_remove(tabla->asignaciones, indice);
    free(asignacion);

    pthread_mutex_unlock(&mutex_memoria);

    log_info(logger, "## JID: %u - Liberación - Dirección Lógica: %u - Tamaño: %u",
             jid, dir_logica, tamanio);
    return 0;
}

t_resultado_marco memoria_obtener_marco(uint32_t jid, uint32_t nro_pagina, uint32_t* marco_out)
{
    aplicar_retardo_memoria();

    pthread_mutex_lock(&mutex_memoria);

    t_tabla_paginas* tabla = buscar_tabla(jid);
    if (tabla == NULL) {
        pthread_mutex_unlock(&mutex_memoria);
        log_error(logger, "JID %u: se pidió un marco de un Job que no existe", jid);
        return MEMORIA_ERROR;
    }

    t_pagina* pagina = buscar_pagina(tabla, nro_pagina);
    if (pagina == NULL) {
        pthread_mutex_unlock(&mutex_memoria);
        log_error(logger, "JID %u: la página %u no pertenece a ninguna asignación vigente",
                  jid, nro_pagina);
        return MEMORIA_ERROR;
    }

    if (!pagina->residente) {
        pthread_mutex_unlock(&mutex_memoria);
        log_debug(logger, "JID %u: Page Fault en la página %u", jid, nro_pagina);
        return MEMORIA_PAGE_FAULT;
    }

    marcos[pagina->marco].lockeada = true;
    reemplazo_notificar_acceso(marcos, pagina->marco, false);
    *marco_out = (uint32_t) pagina->marco;

    pthread_mutex_unlock(&mutex_memoria);
    return MEMORIA_MARCO_OK;
}

static int desalojar_marco(uint32_t nro_marco)
{
    uint32_t jid_victima    = marcos[nro_marco].jid;
    uint32_t pagina_victima = marcos[nro_marco].nro_pagina;

    log_info(logger, "## Reemplazo - Marco: %u - JID Víctima: %u - Página Víctima: %u",
             nro_marco, jid_victima, pagina_victima);

    t_tabla_paginas* tabla = buscar_tabla(jid_victima);
    t_pagina* pagina = tabla != NULL ? buscar_pagina(tabla, pagina_victima) : NULL;

    if (pagina == NULL) {

        log_warning(logger, "El marco %u decía pertenecer al JID %u página %u, que ya no "
                            "está asignada. Se recicla el marco sin bajarlo al Offload",
                    nro_marco, jid_victima, pagina_victima);
        marcar_marco_libre(nro_marco);
        return 0;
    }

    // Sólo se escribe en el Offload una víctima modificada: si no, su copia del Offload ya está al día
    // (o nunca se escribió y se vuelve a cargar en cero)
    if (marcos[nro_marco].bit_modificado) {
        if (offload_escribir(pagina->slot_offload, direccion_del_marco(nro_marco)) < 0) {
            log_error(logger, "JID %u: falló la bajada de la página %u al Offload",
                      jid_victima, pagina_victima);
            return -1;
        }
        log_info(logger, "## JID: %u - Bajada al Offload - Página: %u", jid_victima, pagina_victima);
        pagina->respaldada = true;
    }

    pagina->residente  = false;
    pagina->marco      = -1;

    marcar_marco_libre(nro_marco);
    return 0;
}

int memoria_cargar_pagina(uint32_t jid, uint32_t nro_pagina)
{
    aplicar_retardo_memoria();

    pthread_mutex_lock(&mutex_memoria);

    t_tabla_paginas* tabla = buscar_tabla(jid);
    if (tabla == NULL) {
        pthread_mutex_unlock(&mutex_memoria);
        log_error(logger, "JID %u: se pidió cargar una página de un Job que no existe", jid);
        return -1;
    }

    t_pagina* pagina = buscar_pagina(tabla, nro_pagina);
    if (pagina == NULL) {
        pthread_mutex_unlock(&mutex_memoria);
        log_error(logger, "JID %u: se pidió cargar la página %u, que no pertenece a ninguna "
                          "asignación vigente",
                  jid, nro_pagina);
        return -1;
    }

    if (pagina->residente) {
        pthread_mutex_unlock(&mutex_memoria);
        log_debug(logger, "JID %u: la página %u ya estaba residente en el marco %d",
                  jid, nro_pagina, pagina->marco);
        return 0;
    }

    int marco = buscar_marco_libre();
    if (marco < 0) {
        marco = reemplazo_elegir_victima(marcos, (int) cantidad_marcos);
        if (marco < 0) {
            pthread_mutex_unlock(&mutex_memoria);
            log_error(logger, "JID %u: no se pudo cargar la página %u, no hay marcos libres "
                              "ni víctimas desbloqueadas",
                      jid, nro_pagina);
            return -1;
        }
        if (desalojar_marco((uint32_t) marco) < 0) {
            pthread_mutex_unlock(&mutex_memoria);
            return -1;
        }
    }

    void* destino = direccion_del_marco((uint32_t) marco);

    if (pagina->respaldada) {
        if (offload_leer(pagina->slot_offload, destino) < 0) {
            pthread_mutex_unlock(&mutex_memoria);
            log_error(logger, "JID %u: falló la subida de la página %u desde el Offload",
                      jid, nro_pagina);
            return -1;
        }
    } else {

        memset(destino, 0, tam_pagina_actual);
    }

    marcos[marco].ocupado        = true;
    marcos[marco].jid            = jid;
    marcos[marco].nro_pagina     = nro_pagina;
    marcos[marco].lockeada       = false;
    marcos[marco].bit_modificado = false;
    reemplazo_notificar_acceso(marcos, marco, false);

    pagina->residente = true;
    pagina->marco     = marco;

    pthread_mutex_unlock(&mutex_memoria);

    log_info(logger, "## JID: %u - Subida a Memoria - Página: %u - Marco: %d",
             jid, nro_pagina, marco);
    return 0;
}

static bool validar_rango(uint32_t jid, uint32_t dir_fisica, uint32_t tamanio, char* operacion)
{
    if (tamanio == 0) {
        log_error(logger, "JID %u: %s de 0 bytes en la dirección física %u",
                  jid, operacion, dir_fisica);
        return false;
    }
    if (dir_fisica >= tam_memoria_total || tamanio > tam_memoria_total - dir_fisica) {
        log_error(logger, "JID %u: %s fuera de la memoria - Dir. Física: %u - Tamaño: %u "
                          "(la memoria tiene %u bytes)",
                  jid, operacion, dir_fisica, tamanio, tam_memoria_total);
        return false;
    }

    uint32_t marco_inicio = dir_fisica / tam_pagina_actual;
    uint32_t marco_fin    = (dir_fisica + tamanio - 1) / tam_pagina_actual;
    if (marco_inicio != marco_fin) {
        log_error(logger, "JID %u: %s cruza el límite del marco %u - Dir. Física: %u - "
                          "Tamaño: %u. El acceso debe partirse por página",
                  jid, operacion, marco_inicio, dir_fisica, tamanio);
        return false;
    }

    if (!marcos[marco_inicio].ocupado || marcos[marco_inicio].jid != jid) {
        log_error(logger, "JID %u: %s sobre el marco %u, que no le pertenece "
                          "(Dir. Física: %u)",
                  jid, operacion, marco_inicio, dir_fisica);
        return false;
    }
    return true;
}

void* memoria_leer(uint32_t jid, uint32_t dir_fisica, uint32_t tamanio)
{
    aplicar_retardo_memoria();

    pthread_mutex_lock(&mutex_memoria);

    if (!validar_rango(jid, dir_fisica, tamanio, "Lectura")) {
        pthread_mutex_unlock(&mutex_memoria);
        return NULL;
    }

    void* contenido = malloc(tamanio);
    memcpy(contenido, memoria_fisica + dir_fisica, tamanio);
    reemplazo_notificar_acceso(marcos, (int) (dir_fisica / tam_pagina_actual), false);

    pthread_mutex_unlock(&mutex_memoria);

    log_info(logger, "## JID: %u - Lectura - Dir. Física: %u - Tamaño: %u",
             jid, dir_fisica, tamanio);
    return contenido;
}

int memoria_escribir(uint32_t jid, uint32_t dir_fisica, void* contenido, uint32_t tamanio)
{
    aplicar_retardo_memoria();

    pthread_mutex_lock(&mutex_memoria);

    if (!validar_rango(jid, dir_fisica, tamanio, "Escritura")) {
        pthread_mutex_unlock(&mutex_memoria);
        return -1;
    }

    memcpy(memoria_fisica + dir_fisica, contenido, tamanio);
    reemplazo_notificar_acceso(marcos, (int) (dir_fisica / tam_pagina_actual), true);

    pthread_mutex_unlock(&mutex_memoria);

    log_info(logger, "## JID: %u - Escritura - Dir. Física: %u - Tamaño: %u",
             jid, dir_fisica, tamanio);
    return 0;
}

void memoria_deslockear(uint32_t jid)
{
    pthread_mutex_lock(&mutex_memoria);

    uint32_t deslockeados = 0;
    for (uint32_t i = 0; i < cantidad_marcos; i++) {
        if (marcos[i].ocupado && marcos[i].jid == jid && marcos[i].lockeada) {
            marcos[i].lockeada = false;
            deslockeados++;
        }
    }

    pthread_mutex_unlock(&mutex_memoria);
    log_debug(logger, "JID %u: se deslockearon %u marcos", jid, deslockeados);
}

void memoria_finalizar_job(uint32_t jid)
{
    pthread_mutex_lock(&mutex_memoria);

    int indice = -1;
    t_tabla_paginas* tabla = NULL;
    for (int i = 0; i < list_size(tablas_de_paginas); i++) {
        t_tabla_paginas* candidata = list_get(tablas_de_paginas, i);
        if (candidata->jid == jid) {
            indice = i;
            tabla = candidata;
            break;
        }
    }

    if (tabla == NULL) {
        pthread_mutex_unlock(&mutex_memoria);
        log_warning(logger, "Se pidió finalizar el JID %u, que no tiene tabla de páginas", jid);
        return;
    }

    for (int i = 0; i < list_size(tabla->paginas); i++) {
        t_pagina* pagina = list_get(tabla->paginas, i);
        if (!pagina->asignada) continue;
        if (pagina->residente) {
            marcar_marco_libre((uint32_t) pagina->marco);
        }
        offload_liberar_slot(pagina->slot_offload);
    }

    list_remove(tablas_de_paginas, indice);
    destruir_tabla(tabla);

    pthread_mutex_unlock(&mutex_memoria);
    log_debug(logger, "JID %u: liberados todos sus marcos, slots de Offload y estructuras", jid);
}

void memoria_obtener_info(t_info_memoria* info)
{
    pthread_mutex_lock(&mutex_memoria);

    info->tam_memoria      = tam_memoria_total;
    info->tam_pagina       = tam_pagina_actual;
    info->marcos_totales   = cantidad_marcos;
    info->marcos_libres    = 0;
    info->marcos_lockeados = 0;

    for (uint32_t i = 0; i < cantidad_marcos; i++) {
        if (!marcos[i].ocupado) info->marcos_libres++;
        else if (marcos[i].lockeada) info->marcos_lockeados++;
    }

    info->jobs_actuales = (uint32_t) list_size(tablas_de_paginas);
    info->algoritmo     = algoritmo_configurado;

    pthread_mutex_unlock(&mutex_memoria);

    info->offload_slots_totales  = offload_slots_totales();
    info->offload_slots_ocupados = offload_slots_ocupados();
}

t_list* memoria_listar_jobs(void)
{
    t_list* resultado = list_create();

    pthread_mutex_lock(&mutex_memoria);

    for (int i = 0; i < list_size(tablas_de_paginas); i++) {
        t_tabla_paginas* tabla = list_get(tablas_de_paginas, i);

        t_info_job* info = malloc(sizeof(t_info_job));
        info->jid                = tabla->jid;
        info->paginas_totales    = 0;
        info->paginas_residentes = 0;

        for (int j = 0; j < list_size(tabla->paginas); j++) {
            t_pagina* pagina = list_get(tabla->paginas, j);
            if (!pagina->asignada) continue;
            info->paginas_totales++;
            if (pagina->residente) info->paginas_residentes++;
        }

        list_add(resultado, info);
    }

    pthread_mutex_unlock(&mutex_memoria);
    return resultado;
}

static double porcentaje(uint32_t parte, uint32_t total)
{
    return total == 0 ? 0.0 : (100.0 * parte) / total;
}

static void comando_info(void)
{
    t_info_memoria info;
    memoria_obtener_info(&info);

    uint32_t marcos_ocupados = info.marcos_totales - info.marcos_libres;

    printf("\n--- INFO ---\n");
    printf("Memoria   : %u bytes en %u marcos de %u bytes\n",
           info.tam_memoria, info.marcos_totales, info.tam_pagina);
    printf("Ocupación : %.2f%% (%u/%u marcos ocupados)\n",
           porcentaje(marcos_ocupados, info.marcos_totales),
           marcos_ocupados, info.marcos_totales);
    printf("Marcos    : %u libres | %u lockeados | %u totales\n",
           info.marcos_libres, info.marcos_lockeados, info.marcos_totales);
    printf("Offload   : %.2f%% (%u/%u slots ocupados)\n",
           porcentaje(info.offload_slots_ocupados, info.offload_slots_totales),
           info.offload_slots_ocupados, info.offload_slots_totales);
    printf("Reemplazo : %s\n", reemplazo_algoritmo_to_string(info.algoritmo));
    printf("Jobs      : %u\n\n", info.jobs_actuales);
}

static void comando_tls(void)
{
    t_list* jobs = memoria_listar_jobs();

    printf("\n--- TLS ---\n");
    if (list_is_empty(jobs)) {
        printf("No hay Jobs registrados\n\n");
        list_destroy(jobs);
        return;
    }

    printf("%-10s %-12s %-10s\n", "JID", "RESIDENTES", "TOTALES");
    for (int i = 0; i < list_size(jobs); i++) {
        t_info_job* info = list_get(jobs, i);
        printf("%-10u %-12u %-10u\n", info->jid, info->paginas_residentes, info->paginas_totales);
    }
    printf("\n");

    list_destroy_and_destroy_elements(jobs, free);
}

static void comando_help(void)
{
    printf("\nComandos disponibles:\n");
    printf("  INFO  - ocupación de memoria y Offload, estado de los marcos, Jobs actuales\n");
    printf("  TLS   - Jobs registrados con sus páginas residentes y totales\n");
    printf("  HELP  - esta ayuda\n\n");
}

static void* loop_consola(void* arg)
{
    (void) arg;

    // readline atrapa SIGINT/SIGTERM y los atiende recién en el próximo Enter: sin esto Ctrl+C no corta la Placa
    rl_catch_signals = 0;

    while (1) {
        char* linea = readline("Placa > ");

        if (linea == NULL) {
            log_debug(logger, "Consola cerrada (EOF en stdin)");
            return NULL;
        }

        string_trim(&linea);

        if (strlen(linea) == 0) {
            free(linea);
            continue;
        }

        if (strcasecmp(linea, "INFO") == 0) {
            comando_info();
        } else if (strcasecmp(linea, "TLS") == 0) {
            comando_tls();
        } else if (strcasecmp(linea, "HELP") == 0) {
            comando_help();
        } else {
            printf("Comando desconocido: \"%s\". Probá HELP.\n", linea);
        }

        free(linea);
    }

    return NULL;
}

void consola_iniciar(void)
{
    pthread_t hilo_consola;
    pthread_create(&hilo_consola, NULL, loop_consola, NULL);
    pthread_detach(hilo_consola);
}

static void atender_crear_job(int socket, void* stream, int size)
{
    t_req_crear_job req = placa_parsear_crear_job(stream, size);

    int rc = jobs_crear(req.jid, req.nombre_archivo);
    if (rc == 0) {
        memoria_crear_job(req.jid);
    }

    placa_enviar_respuesta_vacia(socket, rc == 0 ? OK : ERROR);
    free(req.nombre_archivo);
}

static void atender_obtener_instruccion(int socket, void* stream, int size)
{
    t_req_instruccion req = placa_parsear_obtener_instruccion(stream, size);

    char* linea = jobs_obtener_instruccion(req.jid, req.pc);
    if (linea == NULL) {
        placa_enviar_respuesta_vacia(socket, ERROR);
        return;
    }

    t_paquete* respuesta = placa_armar_instruccion_ok(linea);
    enviar_paquete(respuesta, socket);
    eliminar_paquete(respuesta);
    free(linea);
}

static void atender_asignar_espacio(int socket, void* stream, int size)
{
    t_req_asignar req = placa_parsear_asignar_espacio(stream, size);

    uint32_t dir_logica = 0;
    if (memoria_asignar(req.jid, req.tamanio, &dir_logica) == 0) {
        placa_enviar_respuesta_uint32(socket, OK, dir_logica);
    } else {

        placa_enviar_respuesta_vacia(socket, ERROR);
    }
}

static void atender_liberar_espacio(int socket, void* stream, int size)
{
    t_req_liberar req = placa_parsear_liberar_espacio(stream, size);
    int rc = memoria_liberar(req.jid, req.dir_logica);
    placa_enviar_respuesta_vacia(socket, rc == 0 ? OK : ERROR);
}

static void atender_tam_pagina(int socket)
{
    placa_enviar_respuesta_uint32(socket, OK, memoria_tam_pagina());
}

static void atender_obtener_marco(int socket, void* stream, int size)
{
    t_req_pagina req = placa_parsear_pagina(stream, size);

    uint32_t marco = 0;
    switch (memoria_obtener_marco(req.jid, req.nro_pagina, &marco)) {
        case MEMORIA_MARCO_OK:
            placa_enviar_respuesta_uint32(socket, OK, marco);
            break;
        case MEMORIA_PAGE_FAULT:
            placa_enviar_respuesta_vacia(socket, (op_code) PLACA_OP_PAGE_FAULT);
            break;
        default:
            placa_enviar_respuesta_vacia(socket, ERROR);
    }
}

static void atender_cargar_pagina(int socket, void* stream, int size)
{
    t_req_pagina req = placa_parsear_pagina(stream, size);
    int rc = memoria_cargar_pagina(req.jid, req.nro_pagina);
    placa_enviar_respuesta_vacia(socket, rc == 0 ? OK : ERROR);
}

static void atender_leer_datos(int socket, void* stream, int size)
{
    t_req_leer req = placa_parsear_leer_datos(stream, size);

    void* contenido = memoria_leer(req.jid, req.dir_fisica, req.tamanio);
    if (contenido == NULL) {
        placa_enviar_respuesta_vacia(socket, ERROR);
        return;
    }

    t_paquete* respuesta = placa_armar_lectura_ok(contenido, req.tamanio);
    enviar_paquete(respuesta, socket);
    eliminar_paquete(respuesta);
    free(contenido);
}

static void atender_escribir_datos(int socket, void* stream, int size)
{
    t_req_escribir req = placa_parsear_escribir_datos(stream, size);

    int rc = memoria_escribir(req.jid, req.dir_fisica, req.contenido, req.tamanio);
    placa_enviar_respuesta_vacia(socket, rc == 0 ? OK : ERROR);
    free(req.contenido);
}

static void atender_deslockear(int socket, void* stream, int size)
{
    uint32_t jid = placa_parsear_solo_jid(stream, size);
    memoria_deslockear(jid);
    placa_enviar_respuesta_vacia(socket, OK);
}

static void atender_finalizar_job(int socket, void* stream, int size)
{
    uint32_t jid = placa_parsear_solo_jid(stream, size);
    memoria_finalizar_job(jid);
    jobs_finalizar(jid);
    placa_enviar_respuesta_vacia(socket, OK);
}

static void atender_mensaje(int socket, void* stream, int size, t_modulo modulo)
{
    t_buffer* buffer = buffer_wrap(stream, (uint32_t) size);
    char* mensaje = buffer_read_string(buffer);

    log_info(logger, "Paquete de prueba recibido de %s: %s", modulo_to_string(modulo), mensaje);

    free(mensaje);
    buffer_destroy_keep_stream(buffer);

    t_paquete* respuesta = crear_paquete(MENSAJE);
    agregar_string_a_paquete(respuesta, "OK - paquete recibido por Placa");
    enviar_paquete(respuesta, socket);
    eliminar_paquete(respuesta);
}

static bool payload_presente(int socket, void* stream, int operacion)
{
    if (stream != NULL) return true;
    log_error(logger, "Pedido sin payload para la operación %d", operacion);
    placa_enviar_respuesta_vacia(socket, ERROR);
    return false;
}

static void* atender_cliente(void* arg)
{
    int socket_cliente = *(int*) arg;
    free(arg);

    t_modulo modulo;
    char* identificador = NULL;

    if (recibir_handshake(socket_cliente, &modulo, &identificador) != 0) {
        log_warning(logger, "Handshake inválido - se cierra la conexión");
        cerrar_conexion(socket_cliente);
        return NULL;
    }

    log_info(logger, "## Módulo: %s", modulo_to_string(modulo));
    free(identificador);

    int operacion;
    while ((operacion = recibir_operacion(socket_cliente)) != -1) {
        int size = 0;
        void* stream = recibir_buffer(&size, socket_cliente);

        if (operacion == MENSAJE) {
            if (payload_presente(socket_cliente, stream, operacion)) {
                atender_mensaje(socket_cliente, stream, size, modulo);
            }
            free(stream);
            continue;
        }

        if (!payload_presente(socket_cliente, stream, operacion)) {
            continue;
        }

        switch ((placa_op_code) operacion) {
            case PLACA_OP_CREAR_JOB:
                atender_crear_job(socket_cliente, stream, size);
                break;
            case PLACA_OP_OBTENER_INSTRUCCION:
                atender_obtener_instruccion(socket_cliente, stream, size);
                break;
            case PLACA_OP_ASIGNAR_ESPACIO:
                atender_asignar_espacio(socket_cliente, stream, size);
                break;
            case PLACA_OP_LIBERAR_ESPACIO:
                atender_liberar_espacio(socket_cliente, stream, size);
                break;
            case PLACA_OP_OBTENER_MARCO:
                atender_obtener_marco(socket_cliente, stream, size);
                break;
            case PLACA_OP_CARGAR_PAGINA:
                atender_cargar_pagina(socket_cliente, stream, size);
                break;
            case PLACA_OP_LEER_DATOS:
                atender_leer_datos(socket_cliente, stream, size);
                break;
            case PLACA_OP_ESCRIBIR_DATOS:
                atender_escribir_datos(socket_cliente, stream, size);
                break;
            case PLACA_OP_DESLOCKEAR:
                atender_deslockear(socket_cliente, stream, size);
                break;
            case PLACA_OP_FINALIZAR_JOB:
                atender_finalizar_job(socket_cliente, stream, size);
                break;
            case PLACA_OP_TAM_PAGINA:
                atender_tam_pagina(socket_cliente);
                break;
            default:
                log_warning(logger, "Operación desconocida recibida de %s: %d",
                            modulo_to_string(modulo), operacion);
                placa_enviar_respuesta_vacia(socket_cliente, ERROR);
        }

        free(stream);
    }

    log_info(logger, "Se desconectó el módulo %s", modulo_to_string(modulo));
    cerrar_conexion(socket_cliente);
    return NULL;
}

int servidor_escuchar(char* puerto)
{
    int socket_servidor = iniciar_servidor(puerto);
    if (socket_servidor < 0) {
        log_error(logger, "No se pudo iniciar el servidor de Placa en el puerto %s", puerto);
        return -1;
    }

    log_info(logger, "Servidor de Placa listo - escuchando en el puerto %s", puerto);

    while (1) {
        int socket_cliente = esperar_cliente(socket_servidor);
        if (socket_cliente < 0) continue;

        int* arg = malloc(sizeof(int));
        *arg = socket_cliente;

        pthread_t hilo_cliente;
        pthread_create(&hilo_cliente, NULL, atender_cliente, arg);
        pthread_detach(hilo_cliente);
    }

    cerrar_servidor(socket_servidor);
    return 0;
}

#ifndef PLACA_SIN_MAIN
static void liberar_todo(t_config_placa* cfg)
{
    memoria_destruir();
    offload_destruir();
    jobs_destruir();
    config_placa_destruir(cfg);
    log_destroy(logger);
}


int main(int argc, char* argv[])
{
    if (argc < 2) {
        fprintf(stderr, "Uso: %s [Archivo Config]\n", argv[0]);
        return 1;
    }

    logger = log_create("placa.log", "PLACA", true, LOG_LEVEL_INFO);
    if (logger == NULL) {
        fprintf(stderr, "No se pudo crear el logger de la Placa\n");
        return 1;
    }

    t_config_placa* cfg = config_placa_cargar(argv[1]);
    if (cfg == NULL) {
        log_error(logger, "No se pudo cargar la configuración desde %s", argv[1]);
        log_destroy(logger);
        return 1;
    }
    logger->detail = cfg->log_level;

    jobs_inicializar(cfg->path_instrucciones);

    if (offload_inicializar(cfg->path_offload, cfg->tam_offload,
                            cfg->tam_pagina, cfg->retardo_offload) != 0) {
        liberar_todo(cfg);
        return 1;
    }

    if (memoria_inicializar(cfg->tam_memoria, cfg->tam_pagina,
                            cfg->retardo_memoria, cfg->algoritmo_reemplazo) != 0) {
        liberar_todo(cfg);
        return 1;
    }

    consola_iniciar();

    if (servidor_escuchar(cfg->puerto_escucha) != 0) {
        liberar_todo(cfg);
        return 1;
    }

    liberar_todo(cfg);
    return 0;
}
#endif

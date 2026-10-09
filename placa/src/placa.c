#include "placa.h"
#include "utils_placa.h"
#include <commons/collections/dictionary.h>

static t_log* logger_placa = NULL;

// =============================================================================
// CONFIGURACIÓN
// =============================================================================

// Solo las 3 claves que este subset de checkpoint 2 usa. Cuando se integre
// memoria.c/offload.c (Checkpoint 3) esta lista crece a las 10 del enunciado
// completo (ver placa/src/config_placa.c en la implementación completa).
static const char* CLAVES_OBLIGATORIAS[] = { "PUERTO_ESCUCHA", "LOG_LEVEL", "PATH_INSTRUCCIONES" };
static const int CANTIDAD_CLAVES_OBLIGATORIAS = 3;

// Verifica que el t_config tenga todas las claves de CLAVES_OBLIGATORIAS.
// Loguea con log_error cuál falta (si falta alguna) y devuelve false.
static bool validar_claves(t_config* config)
{
    for (int i = 0; i < CANTIDAD_CLAVES_OBLIGATORIAS; i++) {
        if (!config_has_property(config, (char*) CLAVES_OBLIGATORIAS[i])) {
            log_error(logger_placa, "Falta la clave de configuración obligatoria: %s", CLAVES_OBLIGATORIAS[i]);
            return false;
        }
    }
    return true;
}

// Abre el archivo de config con la commons (config_create), valida las
// claves obligatorias, y arma un t_config_placa propio (con sus strings
// duplicados) para no depender del t_config, que se destruye antes de
// devolver. Devuelve NULL si falta alguna clave.
t_config_placa* config_placa_cargar(char* path_archivo)
{
    t_config* config = config_create(path_archivo);
    if (config == NULL) {
        return NULL;
    }

    if (!validar_claves(config)) {
        config_destroy(config);
        return NULL;
    }

    t_config_placa* cfg = malloc(sizeof(t_config_placa));
    cfg->puerto_escucha     = string_duplicate(config_get_string_value(config, "PUERTO_ESCUCHA"));
    cfg->log_level          = log_level_from_string(config_get_string_value(config, "LOG_LEVEL"));
    cfg->path_instrucciones = string_duplicate(config_get_string_value(config, "PATH_INSTRUCCIONES"));

    config_destroy(config);
    return cfg;
}

// Libera los strings duplicados y la estructura de configuración.
void config_placa_destruir(t_config_placa* cfg)
{
    if (cfg == NULL) return;
    free(cfg->puerto_escucha);
    free(cfg->path_instrucciones);
    free(cfg);
}

// =============================================================================
// MEMORIA DE INSTRUCCIONES (registro de Jobs)
// =============================================================================

typedef struct {
    uint32_t jid;
    t_list*  instrucciones; // de char*, una por línea del .pseudo
} t_job;

static t_dictionary*   jobs_por_id;
static pthread_mutex_t mutex_jobs = PTHREAD_MUTEX_INITIALIZER;
static char*           path_instrucciones_base;

// Convierte un JID numérico a string, para usarlo como clave del
// t_dictionary (que solo acepta claves char*).
static void jid_a_key(uint32_t jid, char* key_out)
{
    sprintf(key_out, "%u", jid);
}

// Concatena PATH_INSTRUCCIONES (base) con el nombre de archivo relativo del
// Job, cuidando de no duplicar la "/" si la base ya termina con una.
static char* armar_path_instrucciones(char* nombre_archivo_relativo)
{
    if (string_ends_with(path_instrucciones_base, "/")) {
        return string_from_format("%s%s", path_instrucciones_base, nombre_archivo_relativo);
    }
    return string_from_format("%s/%s", path_instrucciones_base, nombre_archivo_relativo);
}

// Libera un t_job completo: su lista de líneas de instrucciones y la
// estructura misma. Usado como destructor al remover del diccionario.
static void destruir_job(void* elemento)
{
    t_job* job = (t_job*) elemento;
    list_destroy_and_destroy_elements(job->instrucciones, free);
    free(job);
}

// Inicializa el registro de Jobs: guarda una copia del path base de
// instrucciones y crea el diccionario vacío (jid -> t_job).
void jobs_inicializar(char* path_instrucciones_base_param)
{
    path_instrucciones_base = string_duplicate(path_instrucciones_base_param);
    jobs_por_id = dictionary_create();
}

// Abre el archivo .pseudo del Job, lee todas sus líneas (sin el salto de
// línea final) a una t_list de strings, y registra el Job bajo su JID en el
// diccionario protegido por mutex_jobs. Devuelve -1 si no se pudo abrir el archivo.
int jobs_crear(uint32_t jid, char* nombre_archivo_relativo)
{
    char* path = armar_path_instrucciones(nombre_archivo_relativo);
    FILE* archivo = fopen(path, "r");
    if (archivo == NULL) {
        log_error(logger_placa, "No se pudo abrir el archivo de pseudocódigo del JID %u: %s", jid, path);
        free(path);
        return -1;
    }
    free(path);

    t_list* instrucciones = list_create();
    char* linea = NULL;
    size_t capacidad = 0;
    ssize_t leidos;
    while ((leidos = getline(&linea, &capacidad, archivo)) != -1) {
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
    dictionary_put(jobs_por_id, key, job);
    pthread_mutex_unlock(&mutex_jobs);

    log_info(logger_placa, "## JID: %u - Job Creado", jid);
    return 0;
}

// Busca el Job por JID y devuelve una copia (duplicada) de la línea ubicada
// en la posición `pc` de su lista de instrucciones. Devuelve NULL si el JID
// no existe o si `pc` está fuera de rango.
char* jobs_obtener_instruccion(uint32_t jid, uint32_t pc)
{
    char key[16];
    jid_a_key(jid, key);

    pthread_mutex_lock(&mutex_jobs);
    t_job* job = dictionary_get(jobs_por_id, key);
    if (job == NULL || (int) pc >= list_size(job->instrucciones)) {
        pthread_mutex_unlock(&mutex_jobs);
        return NULL;
    }
    char* linea = string_duplicate(list_get(job->instrucciones, (int) pc));
    pthread_mutex_unlock(&mutex_jobs);

    log_info(logger_placa, "## JID: %u - Obtener instrucción: %u - Instrucción: %s", jid, pc, linea);
    return linea;
}

// Indica si hay un Job registrado con ese JID.
bool jobs_existe(uint32_t jid)
{
    char key[16];
    jid_a_key(jid, key);

    pthread_mutex_lock(&mutex_jobs);
    bool existe = dictionary_has_key(jobs_por_id, key);
    pthread_mutex_unlock(&mutex_jobs);
    return existe;
}

// Remueve el Job del diccionario y libera toda su memoria asociada
// (destruir_job). No-op si el JID no existía.
void jobs_finalizar(uint32_t jid)
{
    char key[16];
    jid_a_key(jid, key);

    pthread_mutex_lock(&mutex_jobs);
    dictionary_remove_and_destroy(jobs_por_id, key, destruir_job);
    pthread_mutex_unlock(&mutex_jobs);
}

// Destruye todos los Jobs registrados y libera el path base de instrucciones.
void jobs_destruir(void)
{
    pthread_mutex_lock(&mutex_jobs);
    dictionary_destroy_and_destroy_elements(jobs_por_id, destruir_job);
    pthread_mutex_unlock(&mutex_jobs);
    free(path_instrucciones_base);
}

// =============================================================================
// SERVIDOR
// =============================================================================

// Hilo dedicado a un socket cliente (Core o Planificador). Primero exige un
// HANDSHAKE válido; si falla, cierra la conexión. Después entra en un loop
// que recibe operaciones: MENSAJE se responde con el texto de prueba del
// Checkpoint 1 (se mantiene intacto a propósito); PLACA_OP_CREAR_JOB y
// PLACA_OP_OBTENER_INSTRUCCION son las únicas dos operaciones nuevas de este
// subset, despachadas contra jobs_crear()/jobs_obtener_instruccion(). Ningún
// otro placa_op_code existe todavía en este recorte. Termina cuando
// recibir_operacion() indica que el socket se cerró (-1).
static void* atender_cliente(void* arg)
{
    int socket_cliente = *(int*) arg;
    free(arg);

    t_modulo modulo;
    char* identificador = NULL;

    if (recibir_handshake(socket_cliente, &modulo, &identificador) != 0) {
        log_warning(logger_placa, "Handshake inválido - se cierra la conexión");
        cerrar_conexion(socket_cliente);
        return NULL;
    }

    log_info(logger_placa, "## Módulo: %s", modulo_to_string(modulo));
    free(identificador);

    int operacion;
    while ((operacion = recibir_operacion(socket_cliente)) != -1) {
        if (operacion == MENSAJE) {
            int size;
            void* stream = recibir_buffer(&size, socket_cliente);
            t_buffer* buffer = buffer_wrap(stream, (uint32_t) size);
            char* mensaje = buffer_read_string(buffer);

            log_info(logger_placa, "Paquete de prueba recibido de %s: %s", modulo_to_string(modulo), mensaje);

            free(mensaje);
            buffer_destroy(buffer);

            t_paquete* respuesta = crear_paquete(MENSAJE);
            agregar_string_a_paquete(respuesta, "OK - paquete recibido por Placa");
            enviar_paquete(respuesta, socket_cliente);
            eliminar_paquete(respuesta);
            continue;
        }

        int size;
        void* stream = recibir_buffer(&size, socket_cliente);

        switch ((placa_op_code) operacion) {
            case PLACA_OP_CREAR_JOB: {
                t_req_crear_job req = placa_parsear_crear_job(stream, size);
                int rc = jobs_crear(req.jid, req.nombre_archivo);
                enviar_operacion(socket_cliente, rc == 0 ? OK : ERROR);
                free(req.nombre_archivo);
                break;
            }
            case PLACA_OP_OBTENER_INSTRUCCION: {
                t_req_instruccion req = placa_parsear_obtener_instruccion(stream, size);
                char* linea = jobs_obtener_instruccion(req.jid, req.pc);
                if (linea != NULL) {
                    t_paquete* resp = placa_armar_instruccion_ok(linea);
                    enviar_paquete(resp, socket_cliente);
                    eliminar_paquete(resp);
                    free(linea);
                } else {
                    enviar_operacion(socket_cliente, ERROR);
                }
                break;
            }
            default:
                log_warning(logger_placa, "Operación desconocida recibida de %s: %d", modulo_to_string(modulo), operacion);
        }

        free(stream);
    }

    log_info(logger_placa, "Se desconectó el módulo %s", modulo_to_string(modulo));
    cerrar_conexion(socket_cliente);
    return NULL;
}

// Punto de entrada del proceso Placa: crea el logger, carga y valida el
// archivo de configuración (argv[1]), inicializa el registro de Jobs,
// levanta el socket servidor, y entra en un loop infinito aceptando
// conexiones entrantes, delegando cada una a atender_cliente() en su propio
// hilo detached. No incluye el hilo de consola (INFO/TLS) porque esos
// comandos dependen de las estructuras de memoria/offload del Checkpoint 3.
int main(int argc, char* argv[])
{
    if (argc < 2) {
        fprintf(stderr, "Uso: %s [Archivo Config]\n", argv[0]);
        return 1;
    }

    logger_placa = log_create("placa.log", "PLACA", true, LOG_LEVEL_INFO);
    if (logger_placa == NULL) {
        fprintf(stderr, "No se pudo crear el logger_placa\n");
        return 1;
    }

    t_config_placa* cfg = config_placa_cargar(argv[1]);
    if (cfg == NULL) {
        log_error(logger_placa, "No se pudo cargar el archivo de configuración: %s", argv[1]);
        log_destroy(logger_placa);
        return 1;
    }
    logger_placa->detail = cfg->log_level; // se creó el logger con LOG_LEVEL_INFO por defecto porque hace falta antes de tener el config parseado

    jobs_inicializar(cfg->path_instrucciones);

    int socket_servidor = iniciar_servidor(cfg->puerto_escucha);
    if (socket_servidor < 0) {
        log_error(logger_placa, "No se pudo iniciar el servidor de Placa en el puerto %s", cfg->puerto_escucha);
        config_placa_destruir(cfg);
        log_destroy(logger_placa);
        return 1;
    }

    log_info(logger_placa, "Servidor de Placa listo - escuchando en el puerto %s", cfg->puerto_escucha);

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
    jobs_destruir();
    config_placa_destruir(cfg);
    log_destroy(logger_placa);
    return 0;
}

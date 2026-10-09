#ifndef PLACA_H_
#define PLACA_H_

#include <utils/utils.h>

typedef struct {
    char*        puerto_escucha;
    t_log_level  log_level;
    char*        path_instrucciones; // carpeta base de los .pseudo de los Jobs
} t_config_placa;

/**
 * Carga y valida el archivo de configuración de la Placa (PUERTO_ESCUCHA,
 * LOG_LEVEL, PATH_INSTRUCCIONES — las únicas claves que este subset usa).
 * Devuelve NULL si falta alguna, logueando el motivo con log_error.
 */
t_config_placa* config_placa_cargar(char* path_archivo);

void config_placa_destruir(t_config_placa* cfg);

// --- Memoria de instrucciones (registro de Jobs) ---
//
// Administra el registro de Jobs y su archivo de pseudocódigo asociado.
// Tiene su propio mutex interno (ver placa.c) — es seguro llamarlo desde
// cualquier hilo de atención de cliente.

void jobs_inicializar(char* path_instrucciones_base);

/** Devuelve 0 en éxito (loguea "## JID: <JID> - Job Creado"), -1 si no pudo abrir el archivo. */
int jobs_crear(uint32_t jid, char* nombre_archivo_relativo);

/**
 * Devuelve la línea (PC-ésima instrucción, 0-indexada) del Job, ya
 * duplicada (el caller hace free), o NULL si el JID o el PC son inválidos.
 * Loguea "## JID: <JID> - Obtener instrucción: <PC> - Instrucción: <...>" en éxito.
 */
char* jobs_obtener_instruccion(uint32_t jid, uint32_t pc);

bool jobs_existe(uint32_t jid);

/** Libera las instrucciones del Job y lo remueve del registro. No-op si no existía. */
void jobs_finalizar(uint32_t jid);

/** Libera todos los Jobs registrados y el path base. Se llama al cerrar el proceso. */
void jobs_destruir(void);

#endif /* PLACA_H_ */

#ifndef JOB_H_
#define JOB_H_

#include <utils/utils.h>
#include <time.h>

// Modelo clásico de 5 estados que pide el enunciado.
typedef enum {
    ESTADO_NEW,
    ESTADO_READY,
    ESTADO_EXEC,
    ESTADO_BLOCKED,
    ESTADO_EXIT
} t_estado_job;

typedef struct {
    uint32_t jid;
    char* path_pseudocodigo;
    t_estado_job estado;
    t_contexto_ejecucion contexto;

    // Socket del Core donde está ejecutando (-1 si no está en EXEC).
    int socket_core_actual;

    // --------- Estadísticas (ver enunciado, sección Estadísticas) ---------
    struct timespec t_creado;           // para "tiempo total de ejecución"
    struct timespec t_entro_estado;     // instante en que entró al estado actual
    double ms_acumulado_new;            // "tiempo acumulado para ingresar"
    double ms_acumulado_ready;          // "tiempo acumulado de espera"
    uint32_t memoria_maxima;            // TODO (checkpoint 3): todavía no hay ALLOC
    int cant_syscalls;
    int cant_page_faults;
    int cant_ready_a_exec;
} t_job;

char* estado_to_string(t_estado_job estado);

t_job* job_create(uint32_t jid, char* path_pseudocodigo);
void   job_destroy(t_job* job);

/** Cambia el estado, acumula el tiempo que pasó en el estado anterior (NEW/READY) y
 *  loguea el formato obligatorio "## (<JID>) Pasa del estado <X> al estado <Y>". */
void job_cambiar_estado(t_job* job, t_estado_job nuevo_estado);

/** Loguea "## (<JID>) finalizó su ejecución con motivo de <MOTIVO>. Estadísticas: <...>". */
void job_loguear_fin(t_job* job, char* motivo);

#endif /* JOB_H_ */

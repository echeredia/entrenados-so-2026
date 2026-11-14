#ifndef JOB_H_
#define JOB_H_

#include <utils/utilsCore.h>
#include <commons/collections/dictionary.h>
#include <time.h>

/* ===== ESTADOS ===== */

typedef enum {
    ESTADO_NEW,
    ESTADO_READY,
    ESTADO_EXEC,
    ESTADO_BLOCKED,
    ESTADO_EXIT
} t_estado_job;

/* ===== JOB ===== */

typedef struct {
    uint32_t     jid;
    char*        path_pseudocodigo;
    t_estado_job estado;
    t_contexto   contexto;
    int          socket_core_actual;
    double       estimacion_rafaga;

    /* Estadísticas */
    struct timespec t_creado;
    struct timespec t_entro_estado;
    double          ms_acumulado_new;
    double          ms_acumulado_ready;
    uint32_t        memoria_actual;
    uint32_t        memoria_maxima;
    t_dictionary*   asignaciones;
    int             cant_syscalls;
    int             cant_page_faults;
    int             cant_ready_a_exec;
} t_job;

char*  estado_to_string(t_estado_job estado);

t_job* job_create(uint32_t jid, char* path_pseudocodigo, double estimacion_inicial);
void   job_destroy(t_job* job);

void   job_cambiar_estado(t_job* job, t_estado_job nuevo_estado);
double job_ms_en_estado_actual(t_job* job);
void   job_registrar_asignacion(t_job* job, uint32_t direccion, uint32_t tamanio);
void   job_registrar_liberacion(t_job* job, uint32_t direccion);
void   job_loguear_fin(t_job* job, char* motivo);

#endif /* JOB_H_ */

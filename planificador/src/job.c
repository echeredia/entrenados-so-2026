#include "job.h"

char* estado_to_string(t_estado_job estado)
{
    switch (estado) {
        case ESTADO_NEW:     return "NEW";
        case ESTADO_READY:   return "READY";
        case ESTADO_EXEC:    return "EXEC";
        case ESTADO_BLOCKED: return "BLOCKED";
        case ESTADO_EXIT:    return "EXIT";
        default:             return "DESCONOCIDO";
    }
}

t_job* job_create(uint32_t jid, char* path_pseudocodigo)
{
    t_job* job = malloc(sizeof(t_job));
    job->jid = jid;
    job->path_pseudocodigo = strdup(path_pseudocodigo);
    job->estado = ESTADO_NEW;
    memset(&job->contexto, 0, sizeof(t_contexto_ejecucion));
    job->socket_core_actual = -1;

    clock_gettime(CLOCK_MONOTONIC, &job->t_creado);
    job->t_entro_estado = job->t_creado;
    job->ms_acumulado_new = 0;
    job->ms_acumulado_ready = 0;
    job->memoria_maxima = 0;
    job->cant_syscalls = 0;
    job->cant_page_faults = 0;
    job->cant_ready_a_exec = 0;

    log_info(logger, "## (%u) Se crea el Job - Estado: NEW", jid);

    return job;
}

void job_destroy(t_job* job)
{
    if (job == NULL) return;
    free(job->path_pseudocodigo);
    free(job);
}

static double ms_desde(struct timespec* desde)
{
    struct timespec ahora;
    clock_gettime(CLOCK_MONOTONIC, &ahora);
    return (ahora.tv_sec - desde->tv_sec) * 1000.0 + (ahora.tv_nsec - desde->tv_nsec) / 1e6;
}

void job_cambiar_estado(t_job* job, t_estado_job nuevo_estado)
{
    double ms_en_estado_anterior = ms_desde(&job->t_entro_estado);

    if (job->estado == ESTADO_NEW)   job->ms_acumulado_new   += ms_en_estado_anterior;
    if (job->estado == ESTADO_READY) job->ms_acumulado_ready += ms_en_estado_anterior;

    t_estado_job anterior = job->estado;
    job->estado = nuevo_estado;
    clock_gettime(CLOCK_MONOTONIC, &job->t_entro_estado);

    if (nuevo_estado == ESTADO_EXEC) job->cant_ready_a_exec++;

    log_info(logger, "## (%u) Pasa del estado %s al estado %s",
             job->jid, estado_to_string(anterior), estado_to_string(nuevo_estado));
}

void job_loguear_fin(t_job* job, char* motivo)
{
    double ms_total = ms_desde(&job->t_creado);

    log_info(logger,
        "## (%u) finalizó su ejecución con motivo de %s. Estadísticas: "
        "tiempo total=%.0fms, tiempo en NEW=%.0fms, tiempo en READY=%.0fms, "
        "memoria máxima=%u, syscalls=%d, page faults=%d, READY->EXEC=%d",
        job->jid, motivo, ms_total, job->ms_acumulado_new, job->ms_acumulado_ready,
        job->memoria_maxima, job->cant_syscalls, job->cant_page_faults, job->cant_ready_a_exec);
}

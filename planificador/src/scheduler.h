#ifndef SCHEDULER_H_
#define SCHEDULER_H_

#include <utils/utilsCore.h>
#include "job.h"

typedef enum {
    ALGORITMO_FIFO,
    ALGORITMO_RR
} t_algoritmo_corto_plazo;

void scheduler_init(t_algoritmo_corto_plazo algoritmo, int quantum_ms, int grado_multiprogramacion);

t_job* scheduler_crear_job_inicial(char* path_pseudocodigo);
t_job* scheduler_crear_job(char* path_pseudocodigo);
void   scheduler_admitir_job(t_job* job);
void   scheduler_registrar_syscall(uint32_t jid_solicitante);

void scheduler_core_conectado(int socket_core);
void scheduler_core_interrumpido(uint32_t jid, t_contexto contexto, t_motivo_devolucion motivo);
void scheduler_job_exit(uint32_t jid, t_contexto contexto);
void scheduler_core_desconectado(int socket_core);

#endif /* SCHEDULER_H_ */

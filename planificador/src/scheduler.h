#ifndef SCHEDULER_H_
#define SCHEDULER_H_

#include "job.h"

typedef enum {
    ALGORITMO_FIFO,
    ALGORITMO_RR,
    ALGORITMO_HRRN
} t_algoritmo_corto_plazo;

void   scheduler_init(t_algoritmo_corto_plazo algoritmo, int quantum_ms, int grado_multiprogramacion,
                      double estimacion_inicial, double alfa);
void   scheduler_crear_job(char* path_pseudocodigo);

/* ===== CORES ===== */

void   scheduler_core_conectado(int socket_core);
void   scheduler_core_desconectado(int socket_core);
void   scheduler_responder_core(int socket_core, t_paquete* respuesta);

/* ===== ESTADÍSTICAS ===== */

void   scheduler_registrar_syscall(uint32_t jid, char* syscall);
void   scheduler_registrar_asignacion(uint32_t jid, uint32_t direccion, uint32_t tamanio);
void   scheduler_registrar_liberacion(uint32_t jid, uint32_t direccion);

/* ===== EL JOB DEJA EL CORE ===== */

void   scheduler_desalojar(int socket_core, uint32_t jid, t_contexto* contexto);
t_job* scheduler_bloquear(int socket_core, uint32_t jid, t_contexto* contexto);
void   scheduler_page_fault(int socket_core, uint32_t jid, t_contexto* contexto, uint32_t pagina);
void   scheduler_finalizar(int socket_core, uint32_t jid, t_contexto* contexto, char* motivo);

/* ===== FIN DE UN BLOQUEO ===== */

void   scheduler_desbloquear(t_job* job);
void   scheduler_finalizar_bloqueado(t_job* job, char* motivo);

#endif /* SCHEDULER_H_ */

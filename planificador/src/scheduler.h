#ifndef SCHEDULER_H_
#define SCHEDULER_H_

#include <utils/utils.h>
#include "job.h"

typedef enum {
    ALGORITMO_FIFO,
    ALGORITMO_RR
} t_algoritmo_corto_plazo;

// =============================================================================
// Protocolo Planificador <-> Core (checkpoint 2, encima del handshake del
// checkpoint 1). Documentado acá porque todavía no existe un docs/PROTOCOLO.md
// formal - cuando se escriba, migrar esto ahí.
//
//   EJECUTAR_JOB   (Plan -> Core): [jid (u32)][contexto]
//                  Core arranca/retoma el ciclo de instrucción de ese Job.
//
//   INTERRUPCION   (Plan -> Core): sin payload.
//                  Aviso async de que se acabó el quantum (RR). El Core lo
//                  tiene que detectar en su paso de "Check Interrupt" y
//                  responder con DEVOLVER_JOB apenas termine el ciclo en
//                  curso (no corta la instrucción a mitad de camino).
//
//   DEVOLVER_JOB   (Core -> Plan): [jid (u32)][motivo (u32, t_motivo_devolucion)][contexto]
//                  El Core libera el Job (y el Core queda libre).
//
//   SYSCALL_INIT_JOB (Core -> Plan): [jid_solicitante (u32)][nombre_archivo (string)]
//                  No bloquea al que la pide: Plan responde OK en el mismo
//                  socket y el Core sigue con el Job que tenía.
// =============================================================================

void scheduler_init(t_algoritmo_corto_plazo algoritmo, int quantum_ms, int grado_multiprogramacion);

/** Crea el Job Inicial (JID 0) y lo deja en NEW, intentando admitirlo/despacharlo. */
t_job* scheduler_crear_job_inicial(char* path_pseudocodigo);

/** INIT_JOB: crea un Job nuevo en NEW, intentando admitirlo/despacharlo. */
t_job* scheduler_crear_job(char* path_pseudocodigo);

/** Suma 1 al contador de syscalls de `jid_solicitante` (para las Estadísticas). */
void scheduler_registrar_syscall(uint32_t jid_solicitante);

/** Un Core terminó el handshake: queda disponible para recibir un Job. */
void scheduler_core_conectado(int socket_core);

/** El Core devolvió el control de `jid` (por fin de quantum o por EXIT). */
void scheduler_core_devolvio_job(uint32_t jid, t_motivo_devolucion motivo, t_contexto_ejecucion contexto);

/** Se cayó la conexión de un Core: si tenía un Job en EXEC, lo vuelve a READY. */
void scheduler_core_desconectado(int socket_core);

#endif /* SCHEDULER_H_ */

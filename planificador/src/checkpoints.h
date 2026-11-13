#ifndef CHECKPOINTS_H_
#define CHECKPOINTS_H_

#include "job.h"

/* ===== PROTOCOLO CON EL STORAGE ===== */

typedef enum {
    STORAGE_OP_GUARDAR_CHECKPOINT = 2000,
    STORAGE_OP_CARGAR_CHECKPOINT,
    STORAGE_OP_ELIMINAR_CHECKPOINT
} storage_op_code;

/* ===== CHECKPOINTS ===== */

void checkpoints_iniciar(int socket_storage);
void checkpoints_solicitar(storage_op_code operacion, t_job* job, t_buffer* payload);

#endif /* CHECKPOINTS_H_ */

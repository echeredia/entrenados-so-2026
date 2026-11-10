#ifndef PROTOCOLO_H_
#define PROTOCOLO_H_

#include <utils/utils.h>

/* ===== OPERACIONES DEL PLANIFICADOR ===== */

typedef enum {
    STORAGE_OP_GUARDAR_CHECKPOINT = 2000,
    STORAGE_OP_CARGAR_CHECKPOINT,
    STORAGE_OP_ELIMINAR_CHECKPOINT
} storage_op_code;

#endif /* PROTOCOLO_H_ */

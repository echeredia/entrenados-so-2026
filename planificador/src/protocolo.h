#ifndef PROTOCOLO_H_
#define PROTOCOLO_H_

#include <utils/utilsCore.h>

/* ===== PROTOCOLO DEL CHECKPOINT 3 (propuesta: pasar a utils cuando lo acuerde el grupo) ===== */

/* CORE → PLANIFICADOR */
//   PAGE_FAULT         [JID][contexto][página]   (el PC sigue en la instrucción que falló)
//   SYSCALL_LOAD_BATCH [JID][contexto][archivo][tamaño][direcciones]
//   SYSCALL_LABEL      [JID][contexto][tamaño][direcciones]
//   SYSCALL_REPORT     [JID][contexto][tamaño][direcciones]
//   [direcciones] = [cantidad] + [dirección física][tamaño] por cada página del rango
typedef enum {
    PAGE_FAULT = DEVOLUCION_CONTEXTO + 1
} op_code_planificador;

/* PLANIFICADOR → PLACA (numeración de la rama placa) */
// Toda respuesta es un paquete: OK / ERROR, con payload solo si hay datos. [datos] = [tamaño][bytes]
typedef enum {
    PLACA_OP_ASIGNAR_ESPACIO = PLACA_OP_OBTENER_INSTRUCCION + 1, // [JID][tamaño]          → OK + [dirección lógica]
    PLACA_OP_LIBERAR_ESPACIO,                                     // [JID][dirección lógica]
    PLACA_OP_OBTENER_MARCO,                                       // (la usa el Core)
    PLACA_OP_CARGAR_PAGINA,                                       // [JID][página]
    PLACA_OP_LEER,                                                // [JID][dirección física][tamaño] → OK + [datos]
    PLACA_OP_ESCRIBIR,                                            // [JID][dirección física][datos]
    PLACA_OP_DESLOCKEAR,                                          // [JID]
    PLACA_OP_FINALIZAR_JOB                                        // [JID]
} placa_op_code_planificador;

typedef struct {
    uint32_t direccion;
    uint32_t tamanio;
} t_direccion_fisica;

#endif /* PROTOCOLO_H_ */

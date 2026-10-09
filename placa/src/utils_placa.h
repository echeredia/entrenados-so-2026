#ifndef UTILS_PLACA_H_
#define UTILS_PLACA_H_

#include <utils/utils.h>

// =============================================================================
// PROTOCOLO PLACA <-> CORE/PLANIFICADOR — SUBSET CHECKPOINT 2
// =============================================================================
//
// A diferencia de la versión actual de placa/src/protocolo.h (que define las
// 9 operaciones completas del enunciado y queda local a placa/), este header
// está pensado para ser incluido también por core/ y planificador/: son las
// únicas dos operaciones que el Checkpoint 2 necesita, porque ese checkpoint
// es "aún sin memoria de datos ni MMU" (EntrenadOS.md, Check de Control
// Obligatorio 2). Las operaciones de memoria de usuario (ASIGNAR_ESPACIO,
// OBTENER_MARCO, CARGAR_PAGINA, LEER/ESCRIBIR_DATOS, DESLOCKEAR) y el
// comando FINALIZAR_JOB quedan para cuando se integre memoria.c/offload.c en
// el Checkpoint 3 — no están acá para no comprometer op_codes que todavía no
// se van a usar.
//
// Los op_codes arrancan en 1000 para no colisionar con el enum `op_code` de
// utils.h (HANDSHAKE..ERROR, 1..17). Las respuestas sin payload propio
// reutilizan los códigos genéricos OK/ERROR de utils.h.
//
// =============================================================================

typedef enum {
    PLACA_OP_CREAR_JOB = 1000,
    PLACA_OP_OBTENER_INSTRUCCION
} placa_op_code;

typedef struct {
    uint32_t jid;
    char*    nombre_archivo; // relativo a PATH_INSTRUCCIONES; caller hace free
} t_req_crear_job;

typedef struct {
    uint32_t jid;
    uint32_t pc;
} t_req_instruccion;

// --- Creación de Job ---
// Pedido: jid + nombre de archivo de pseudocódigo. Respuesta: OK / ERROR
// (código genérico de utils.h, sin payload adicional).

/** Arma el paquete PLACA_OP_CREAR_JOB con jid + nombre de archivo. */
t_paquete* placa_armar_crear_job(uint32_t jid, char* nombre_archivo);

/** Parsea el payload de PLACA_OP_CREAR_JOB. El nombre_archivo devuelto es del caller (hacer free). */
t_req_crear_job placa_parsear_crear_job(void* stream, int size);

// --- Obtener instrucción ---
// Pedido: jid + pc. Respuesta: OK + string con la línea de instrucción, o
// ERROR si el jid o el pc son inválidos.

/** Arma el paquete PLACA_OP_OBTENER_INSTRUCCION con jid + program counter. */
t_paquete* placa_armar_obtener_instruccion(uint32_t jid, uint32_t pc);

/** Parsea el payload de PLACA_OP_OBTENER_INSTRUCCION. */
t_req_instruccion placa_parsear_obtener_instruccion(void* stream, int size);

/** Arma la respuesta OK a OBTENER_INSTRUCCION, con la línea de instrucción pedida. */
t_paquete* placa_armar_instruccion_ok(char* linea_instruccion);

/** Parsea la respuesta OK a OBTENER_INSTRUCCION. Devuelve un string del caller (hacer free). */
char* placa_parsear_instruccion_ok(void* stream, int size);

#endif /* UTILS_PLACA_H_ */

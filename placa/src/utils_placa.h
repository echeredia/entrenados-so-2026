#include <utils/utils.h>

typedef enum {
    PLACA_OP_CREAR_JOB = 1000,
    PLACA_OP_OBTENER_INSTRUCCION,
    PLACA_OP_ASIGNAR_ESPACIO,
    PLACA_OP_LIBERAR_ESPACIO,
    PLACA_OP_OBTENER_MARCO,
    PLACA_OP_CARGAR_PAGINA,
    PLACA_OP_LEER_DATOS,
    PLACA_OP_ESCRIBIR_DATOS,
    PLACA_OP_DESLOCKEAR,
    PLACA_OP_FINALIZAR_JOB,

    PLACA_OP_PAGE_FAULT
} placa_op_code;

typedef struct {
    uint32_t jid;
    char*    nombre_archivo;
} t_req_crear_job;

typedef struct {
    uint32_t jid;
    uint32_t pc;
} t_req_instruccion;

typedef struct {
    uint32_t jid;
    uint32_t tamanio;
} t_req_asignar;

typedef struct {
    uint32_t jid;
    uint32_t dir_logica;
} t_req_liberar;

typedef struct {
    uint32_t jid;
    uint32_t nro_pagina;
} t_req_pagina;

typedef struct {
    uint32_t jid;
    uint32_t dir_fisica;
    uint32_t tamanio;
} t_req_leer;

typedef struct {
    uint32_t jid;
    uint32_t dir_fisica;
    uint32_t tamanio;
    void*    contenido;
} t_req_escribir;

int placa_enviar_respuesta_vacia(int socket, op_code codigo);

int placa_enviar_respuesta_uint32(int socket, op_code codigo, uint32_t valor);

t_paquete* placa_armar_crear_job(uint32_t jid, char* nombre_archivo);
t_paquete* placa_armar_obtener_instruccion(uint32_t jid, uint32_t pc);
t_paquete* placa_armar_asignar_espacio(uint32_t jid, uint32_t tamanio);
t_paquete* placa_armar_liberar_espacio(uint32_t jid, uint32_t dir_logica);
t_paquete* placa_armar_obtener_marco(uint32_t jid, uint32_t nro_pagina);
t_paquete* placa_armar_cargar_pagina(uint32_t jid, uint32_t nro_pagina);
t_paquete* placa_armar_leer_datos(uint32_t jid, uint32_t dir_fisica, uint32_t tamanio);
t_paquete* placa_armar_escribir_datos(uint32_t jid, uint32_t dir_fisica, void* contenido, uint32_t tamanio);
t_paquete* placa_armar_deslockear(uint32_t jid);
t_paquete* placa_armar_finalizar_job(uint32_t jid);

t_req_crear_job   placa_parsear_crear_job(void* stream, int size);
t_req_instruccion placa_parsear_obtener_instruccion(void* stream, int size);
t_req_asignar     placa_parsear_asignar_espacio(void* stream, int size);
t_req_liberar     placa_parsear_liberar_espacio(void* stream, int size);
t_req_pagina      placa_parsear_pagina(void* stream, int size);
t_req_leer        placa_parsear_leer_datos(void* stream, int size);
t_req_escribir    placa_parsear_escribir_datos(void* stream, int size);
uint32_t          placa_parsear_solo_jid(void* stream, int size);

t_paquete* placa_armar_instruccion_ok(char* linea_instruccion);

t_paquete* placa_armar_lectura_ok(void* contenido, uint32_t tamanio);

char* placa_parsear_instruccion_ok(void* stream, int size);

uint32_t placa_parsear_respuesta_uint32(void* stream, int size);

void* placa_parsear_lectura_ok(void* stream, int size, uint32_t* tamanio_out);

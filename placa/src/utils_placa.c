#include "utils_placa.h"

int placa_enviar_respuesta_vacia(int socket, op_code codigo)
{
    t_paquete* paq = crear_paquete(codigo);
    int rc = enviar_paquete(paq, socket);
    eliminar_paquete(paq);
    return rc;
}

int placa_enviar_respuesta_uint32(int socket, op_code codigo, uint32_t valor)
{
    t_paquete* paq = crear_paquete(codigo);
    agregar_uint32_a_paquete(paq, valor);
    int rc = enviar_paquete(paq, socket);
    eliminar_paquete(paq);
    return rc;
}

t_paquete* placa_armar_crear_job(uint32_t jid, char* nombre_archivo)
{
    t_paquete* paq = crear_paquete((op_code) PLACA_OP_CREAR_JOB);
    agregar_uint32_a_paquete(paq, jid);
    agregar_string_a_paquete(paq, nombre_archivo);
    return paq;
}

static t_paquete* armar_dos_uint32(placa_op_code op, uint32_t a, uint32_t b)
{
    t_paquete* paq = crear_paquete((op_code) op);
    agregar_uint32_a_paquete(paq, a);
    agregar_uint32_a_paquete(paq, b);
    return paq;
}

static t_paquete* armar_solo_jid(placa_op_code op, uint32_t jid)
{
    t_paquete* paq = crear_paquete((op_code) op);
    agregar_uint32_a_paquete(paq, jid);
    return paq;
}

t_paquete* placa_armar_obtener_instruccion(uint32_t jid, uint32_t pc)
{
    return armar_dos_uint32(PLACA_OP_OBTENER_INSTRUCCION, jid, pc);
}

t_paquete* placa_armar_asignar_espacio(uint32_t jid, uint32_t tamanio)
{
    return armar_dos_uint32(PLACA_OP_ASIGNAR_ESPACIO, jid, tamanio);
}

t_paquete* placa_armar_liberar_espacio(uint32_t jid, uint32_t dir_logica)
{
    return armar_dos_uint32(PLACA_OP_LIBERAR_ESPACIO, jid, dir_logica);
}

t_paquete* placa_armar_obtener_marco(uint32_t jid, uint32_t nro_pagina)
{
    return armar_dos_uint32(PLACA_OP_OBTENER_MARCO, jid, nro_pagina);
}

t_paquete* placa_armar_cargar_pagina(uint32_t jid, uint32_t nro_pagina)
{
    return armar_dos_uint32(PLACA_OP_CARGAR_PAGINA, jid, nro_pagina);
}

t_paquete* placa_armar_leer_datos(uint32_t jid, uint32_t dir_fisica, uint32_t tamanio)
{
    t_paquete* paq = crear_paquete((op_code) PLACA_OP_LEER_DATOS);
    agregar_uint32_a_paquete(paq, jid);
    agregar_uint32_a_paquete(paq, dir_fisica);
    agregar_uint32_a_paquete(paq, tamanio);
    return paq;
}

t_paquete* placa_armar_escribir_datos(uint32_t jid, uint32_t dir_fisica, void* contenido, uint32_t tamanio)
{
    t_paquete* paq = crear_paquete((op_code) PLACA_OP_ESCRIBIR_DATOS);
    agregar_uint32_a_paquete(paq, jid);
    agregar_uint32_a_paquete(paq, dir_fisica);
    agregar_a_paquete(paq, contenido, (int) tamanio);
    return paq;
}

t_paquete* placa_armar_deslockear(uint32_t jid)
{
    return armar_solo_jid(PLACA_OP_DESLOCKEAR, jid);
}

t_paquete* placa_armar_finalizar_job(uint32_t jid)
{
    return armar_solo_jid(PLACA_OP_FINALIZAR_JOB, jid);
}

t_req_crear_job placa_parsear_crear_job(void* stream, int size)
{
    t_buffer* buf = buffer_wrap(stream, (uint32_t) size);
    t_req_crear_job req;
    req.jid            = buffer_read_uint32(buf);
    req.nombre_archivo = buffer_read_string(buf);
    buffer_destroy_keep_stream(buf);
    return req;
}

static void parsear_dos_uint32(void* stream, int size, uint32_t* a, uint32_t* b)
{
    t_buffer* buf = buffer_wrap(stream, (uint32_t) size);
    *a = buffer_read_uint32(buf);
    *b = buffer_read_uint32(buf);
    buffer_destroy_keep_stream(buf);
}

t_req_instruccion placa_parsear_obtener_instruccion(void* stream, int size)
{
    t_req_instruccion req;
    parsear_dos_uint32(stream, size, &req.jid, &req.pc);
    return req;
}

t_req_asignar placa_parsear_asignar_espacio(void* stream, int size)
{
    t_req_asignar req;
    parsear_dos_uint32(stream, size, &req.jid, &req.tamanio);
    return req;
}

t_req_liberar placa_parsear_liberar_espacio(void* stream, int size)
{
    t_req_liberar req;
    parsear_dos_uint32(stream, size, &req.jid, &req.dir_logica);
    return req;
}

t_req_pagina placa_parsear_pagina(void* stream, int size)
{
    t_req_pagina req;
    parsear_dos_uint32(stream, size, &req.jid, &req.nro_pagina);
    return req;
}

t_req_leer placa_parsear_leer_datos(void* stream, int size)
{
    t_buffer* buf = buffer_wrap(stream, (uint32_t) size);
    t_req_leer req;
    req.jid        = buffer_read_uint32(buf);
    req.dir_fisica = buffer_read_uint32(buf);
    req.tamanio    = buffer_read_uint32(buf);
    buffer_destroy_keep_stream(buf);
    return req;
}

t_req_escribir placa_parsear_escribir_datos(void* stream, int size)
{
    t_buffer* buf = buffer_wrap(stream, (uint32_t) size);
    t_req_escribir req;
    req.jid        = buffer_read_uint32(buf);
    req.dir_fisica = buffer_read_uint32(buf);
    req.tamanio    = buffer_read_uint32(buf);
    req.contenido  = buffer_read(buf, req.tamanio);
    buffer_destroy_keep_stream(buf);
    return req;
}

uint32_t placa_parsear_solo_jid(void* stream, int size)
{
    t_buffer* buf = buffer_wrap(stream, (uint32_t) size);
    uint32_t jid = buffer_read_uint32(buf);
    buffer_destroy_keep_stream(buf);
    return jid;
}

t_paquete* placa_armar_instruccion_ok(char* linea_instruccion)
{
    t_paquete* paq = crear_paquete(OK);
    agregar_string_a_paquete(paq, linea_instruccion);
    return paq;
}

t_paquete* placa_armar_lectura_ok(void* contenido, uint32_t tamanio)
{
    t_paquete* paq = crear_paquete(OK);
    agregar_a_paquete(paq, contenido, (int) tamanio);
    return paq;
}

char* placa_parsear_instruccion_ok(void* stream, int size)
{
    t_buffer* buf = buffer_wrap(stream, (uint32_t) size);
    char* linea = buffer_read_string(buf);
    buffer_destroy_keep_stream(buf);
    return linea;
}

uint32_t placa_parsear_respuesta_uint32(void* stream, int size)
{
    t_buffer* buf = buffer_wrap(stream, (uint32_t) size);
    uint32_t valor = buffer_read_uint32(buf);
    buffer_destroy_keep_stream(buf);
    return valor;
}

void* placa_parsear_lectura_ok(void* stream, int size, uint32_t* tamanio_out)
{
    t_buffer* buf = buffer_wrap(stream, (uint32_t) size);
    uint32_t tamanio = buffer_read_uint32(buf);
    void* contenido = buffer_read(buf, tamanio);
    buffer_destroy_keep_stream(buf);
    if (tamanio_out) *tamanio_out = tamanio;
    return contenido;
}

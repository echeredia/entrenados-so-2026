#include "utils_placa.h"

// --- Creación de Job ---

// Arma el t_paquete campo por campo, en el orden en que después se van a leer
// del lado del que recibe: jid primero, nombre de archivo después.
t_paquete* placa_armar_crear_job(uint32_t jid, char* nombre_archivo)
{
    t_paquete* paq = crear_paquete((op_code) PLACA_OP_CREAR_JOB);
    agregar_uint32_a_paquete(paq, jid);
    agregar_string_a_paquete(paq, nombre_archivo);
    return paq;
}

// Envuelve el stream recibido en un t_buffer y lee los campos en el mismo
// orden exacto en que se escribieron en placa_armar_crear_job(). Usa
// buffer_destroy_keep_stream porque `stream` es responsabilidad del caller
// (viene de recibir_buffer() y se libera después, en el loop del servidor).
t_req_crear_job placa_parsear_crear_job(void* stream, int size)
{
    t_buffer* buf = buffer_wrap(stream, (uint32_t) size);
    t_req_crear_job req;
    req.jid = buffer_read_uint32(buf);
    req.nombre_archivo = buffer_read_string(buf);
    buffer_destroy_keep_stream(buf);
    return req;
}

// --- Obtener instrucción ---

// Arma el paquete PLACA_OP_OBTENER_INSTRUCCION con jid + program counter.
t_paquete* placa_armar_obtener_instruccion(uint32_t jid, uint32_t pc)
{
    t_paquete* paq = crear_paquete((op_code) PLACA_OP_OBTENER_INSTRUCCION);
    agregar_uint32_a_paquete(paq, jid);
    agregar_uint32_a_paquete(paq, pc);
    return paq;
}

// Parsea el payload de PLACA_OP_OBTENER_INSTRUCCION (jid + pc), en el mismo
// orden en que se escribieron en placa_armar_obtener_instruccion().
t_req_instruccion placa_parsear_obtener_instruccion(void* stream, int size)
{
    t_buffer* buf = buffer_wrap(stream, (uint32_t) size);
    t_req_instruccion req;
    req.jid = buffer_read_uint32(buf);
    req.pc  = buffer_read_uint32(buf);
    buffer_destroy_keep_stream(buf);
    return req;
}

// Respuesta exitosa: reutiliza el op_code genérico OK de utils.h (no hace
// falta uno propio porque el único dato que viaja es la línea de instrucción).
t_paquete* placa_armar_instruccion_ok(char* linea_instruccion)
{
    t_paquete* paq = crear_paquete(OK);
    agregar_string_a_paquete(paq, linea_instruccion);
    return paq;
}

// Parsea la respuesta OK a OBTENER_INSTRUCCION y devuelve la línea leída
// (duplicada; el caller es dueño del string devuelto y debe hacer free).
char* placa_parsear_instruccion_ok(void* stream, int size)
{
    t_buffer* buf = buffer_wrap(stream, (uint32_t) size);
    char* linea = buffer_read_string(buf);
    buffer_destroy_keep_stream(buf);
    return linea;
}

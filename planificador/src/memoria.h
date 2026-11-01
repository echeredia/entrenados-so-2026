#ifndef MEMORIA_H_
#define MEMORIA_H_

#include <utils/utilsCore.h>

void  memoria_iniciar(int socket_placa);

/* ===== JOBS EN LA PLACA ===== */

bool  memoria_crear_job(uint32_t jid, char* archivo);
void  memoria_finalizar_job(uint32_t jid);
bool  memoria_cargar_pagina(uint32_t jid, uint32_t pagina);
void  memoria_deslockear(uint32_t jid);

/* ===== MEMORIA DINÁMICA ===== */

bool  memoria_asignar(uint32_t jid, uint32_t tamanio, uint32_t* direccion_logica);
bool  memoria_liberar(uint32_t jid, uint32_t direccion_logica);

/* ===== ACCESO A LA MEMORIA DEL JOB ===== */

void* memoria_leer(uint32_t jid, t_list* direcciones, uint32_t tamanio);
bool  memoria_escribir(uint32_t jid, t_list* direcciones, void* datos);

#endif /* MEMORIA_H_ */

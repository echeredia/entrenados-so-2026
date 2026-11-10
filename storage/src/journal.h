#ifndef JOURNAL_H_
#define JOURNAL_H_

#include "configuracion.h"

/* INICIO Y FIN */
bool journal_iniciar(t_config_storage* config, bool vaciar);
void journal_destruir(void);

/* ASIENTOS */
bool journal_asentar(char* operacion, char* nombre, t_list* modificaciones, uint32_t* id);
void journal_marcar_aplicado(uint32_t id);

/* RECUPERACIÓN */
void journal_recuperar(void (*aplicar_asiento)(char* nombre, t_list* modificaciones));

#endif /* JOURNAL_H_ */

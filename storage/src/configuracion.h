#ifndef CONFIGURACION_H_
#define CONFIGURACION_H_

#include <utils/utils.h>

typedef struct {
    char*       puerto_escucha;
    t_log_level log_level;
    char*       path_storage;
    int         cant_bloques;
    int         tam_bloque;
    int         bloques_directorio;
    int         retardo_acceso_bloque;
    int         retardo_commit;
    bool        sincronizar_aplicacion;
} t_config_storage;

t_config_storage* config_storage_cargar(char* path_config);
void              config_storage_destruir(t_config_storage* config);

#endif /* CONFIGURACION_H_ */

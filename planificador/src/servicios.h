#ifndef SERVICIOS_H_
#define SERVICIOS_H_

#include "job.h"

typedef enum {
    SERVICIO_LOADER,
    SERVICIO_LABELER,
    SERVICIO_LOGGER
} t_tipo_servicio;

bool servicios_iniciar(char* path_datos, int retardo_loader, char* path_reportes);
void servicios_solicitar(t_tipo_servicio servicio, t_job* job, t_buffer* payload);

#endif /* SERVICIOS_H_ */

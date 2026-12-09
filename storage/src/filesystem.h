#ifndef FILESYSTEM_H_
#define FILESYSTEM_H_

#include "configuracion.h"

#define TAM_FIRMA             11
#define TAM_NOMBRE_CHECKPOINT 23

typedef enum {
    FS_OK,
    FS_NO_EXISTE,
    FS_SIN_ESPACIO,
    FS_DIRECTORIO_LLENO,
    FS_NOMBRE_INVALIDO,
    FS_ERROR_JOURNAL
} t_resultado_fs;

typedef struct {
    char     firma[TAM_FIRMA + 1];
    uint32_t tam_bloque;
    uint32_t cant_bloques;
    uint32_t bloques_directorio;
} t_superbloque;

typedef struct {
    uint8_t  estado;
    char     nombre[TAM_NOMBRE_CHECKPOINT];
    uint32_t tamanio;
    uint32_t primer_bloque;
} t_entrada_directorio;

/* VOLUMEN */
bool fs_iniciar(t_config_storage* config);
void fs_destruir(void);

/* OPERACIONES */
t_resultado_fs fs_guardar_checkpoint(char* nombre, void* contenido, uint32_t tamanio);
t_resultado_fs fs_cargar_checkpoint(char* nombre, uint32_t limite, void** contenido, uint32_t* tamanio);
t_resultado_fs fs_eliminar_checkpoint(char* nombre, uint32_t* tamanio);

/* CONSULTAS */
void                  fs_leer_superbloque(t_superbloque* superbloque);
t_entrada_directorio* fs_leer_directorio(uint32_t* cantidad);
char*                 fs_resultado_to_string(t_resultado_fs resultado);

#endif /* FILESYSTEM_H_ */

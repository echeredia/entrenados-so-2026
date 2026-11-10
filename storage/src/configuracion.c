#include "configuracion.h"


/* ===== CLAVES OBLIGATORIAS ===== */

static char* CLAVES_CONFIG[] = {
    "PUERTO_ESCUCHA", "LOG_LEVEL", "PATH_STORAGE", "CANT_BLOQUES", "TAM_BLOQUE",
    "BLOQUES_DIRECTORIO", "RETARDO_ACCESO_BLOQUE", "RETARDO_COMMIT", NULL
};

static bool tiene_todas_las_claves(t_config* config)
{
    for (int i = 0; CLAVES_CONFIG[i] != NULL; i++) {
        if (!config_has_property(config, CLAVES_CONFIG[i])) {
            log_error(logger, "Falta la clave %s en el archivo de configuración", CLAVES_CONFIG[i]);
            return false;
        }
    }
    return true;
}


/* ===== VALIDACIÓN DE VALORES ===== */

static bool es_potencia_de_dos(int valor)
{
    return valor > 0 && (valor & (valor - 1)) == 0;
}

static bool tiene_valores_validos(t_config_storage* config)
{
    if ((int) config->log_level == -1) {
        log_error(logger, "LOG_LEVEL inválido");
        return false;
    }
    if (config->tam_bloque < 32 || !es_potencia_de_dos(config->tam_bloque)) {
        log_error(logger, "TAM_BLOQUE debe ser una potencia de 2 mayor o igual a 32");
        return false;
    }
    if (config->cant_bloques <= 0 || config->bloques_directorio <= 0) {
        log_error(logger, "CANT_BLOQUES y BLOQUES_DIRECTORIO deben ser mayores a 0");
        return false;
    }
    if (config->retardo_acceso_bloque < 0 || config->retardo_commit < 0) {
        log_error(logger, "Los retardos no pueden ser negativos");
        return false;
    }
    return true;
}


/* ===== CLAVES OPCIONALES ===== */

static bool leer_sincronizar_aplicacion(t_config* config)
{
    return !config_has_property(config, "SINCRONIZAR_APLICACION")
        || string_equals_ignore_case(config_get_string_value(config, "SINCRONIZAR_APLICACION"), "true");
}


/* ===== CARGA ===== */

t_config_storage* config_storage_cargar(char* path_config)
{
    t_config* config = config_create(path_config);
    if (config == NULL) {
        log_error(logger, "No se pudo abrir el archivo de configuración: %s", path_config);
        return NULL;
    }
    if (!tiene_todas_las_claves(config)) {
        config_destroy(config);
        return NULL;
    }

    t_config_storage* config_storage = malloc(sizeof(t_config_storage));
    config_storage->puerto_escucha         = string_duplicate(config_get_string_value(config, "PUERTO_ESCUCHA"));
    config_storage->log_level              = log_level_from_string(config_get_string_value(config, "LOG_LEVEL"));
    config_storage->path_storage           = string_duplicate(config_get_string_value(config, "PATH_STORAGE"));
    config_storage->cant_bloques           = config_get_int_value(config, "CANT_BLOQUES");
    config_storage->tam_bloque             = config_get_int_value(config, "TAM_BLOQUE");
    config_storage->bloques_directorio     = config_get_int_value(config, "BLOQUES_DIRECTORIO");
    config_storage->retardo_acceso_bloque  = config_get_int_value(config, "RETARDO_ACCESO_BLOQUE");
    config_storage->retardo_commit         = config_get_int_value(config, "RETARDO_COMMIT");
    config_storage->sincronizar_aplicacion = leer_sincronizar_aplicacion(config);
    config_destroy(config);

    if (!string_ends_with(config_storage->path_storage, "/")) string_append(&config_storage->path_storage, "/");

    if (!tiene_valores_validos(config_storage)) {
        config_storage_destruir(config_storage);
        return NULL;
    }
    return config_storage;
}

void config_storage_destruir(t_config_storage* config)
{
    if (config == NULL) return;
    free(config->puerto_escucha);
    free(config->path_storage);
    free(config);
}

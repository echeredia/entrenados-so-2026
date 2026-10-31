#include <utils/utils.h>

typedef enum {
    REEMPLAZO_LRU,
    REEMPLAZO_CLOCK_M
} t_algoritmo_reemplazo;

typedef struct {
    bool     ocupado;
    uint32_t jid;
    uint32_t nro_pagina;
    bool     lockeada;
    bool     bit_uso;
    bool     bit_modificado;
    uint64_t ultimo_acceso;
} t_marco;

void reemplazo_inicializar(t_algoritmo_reemplazo algoritmo);

void reemplazo_notificar_acceso(t_marco* marcos, int nro_marco, bool fue_escritura);

int reemplazo_elegir_victima(t_marco* marcos, int cantidad_marcos);

char* reemplazo_algoritmo_to_string(t_algoritmo_reemplazo algoritmo);

int offload_inicializar(char* path, uint32_t tam_offload, uint32_t tam_pagina, uint32_t retardo_ms);

int offload_reservar_slot(void);

void offload_liberar_slot(uint32_t slot);

int offload_escribir(uint32_t slot, void* contenido);

int offload_leer(uint32_t slot, void* destino);

uint32_t offload_slots_totales(void);
uint32_t offload_slots_ocupados(void);

void offload_destruir(void);

void jobs_inicializar(char* path_instrucciones_base);

int jobs_crear(uint32_t jid, char* nombre_archivo_relativo);

char* jobs_obtener_instruccion(uint32_t jid, uint32_t pc);

bool jobs_existe(uint32_t jid);

void jobs_finalizar(uint32_t jid);

void jobs_destruir(void);

typedef struct {
    char*                 puerto_escucha;
    t_log_level           log_level;
    uint32_t              tam_memoria;
    uint32_t              tam_pagina;
    uint32_t              retardo_memoria;
    t_algoritmo_reemplazo algoritmo_reemplazo;
    char*                 path_instrucciones;
    char*                 path_offload;
    uint32_t              tam_offload;
    uint32_t              retardo_offload;
} t_config_placa;

t_config_placa* config_placa_cargar(char* path_archivo);

void config_placa_destruir(t_config_placa* cfg);

typedef enum {
    MEMORIA_MARCO_OK,
    MEMORIA_PAGE_FAULT,
    MEMORIA_ERROR
} t_resultado_marco;

typedef struct {
    uint32_t              tam_memoria;
    uint32_t              tam_pagina;
    uint32_t              marcos_totales;
    uint32_t              marcos_libres;
    uint32_t              marcos_lockeados;
    uint32_t              jobs_actuales;
    uint32_t              offload_slots_totales;
    uint32_t              offload_slots_ocupados;
    t_algoritmo_reemplazo algoritmo;
} t_info_memoria;

typedef struct {
    uint32_t jid;
    uint32_t paginas_totales;
    uint32_t paginas_residentes;
} t_info_job;

int memoria_inicializar(uint32_t tam_memoria, uint32_t tam_pagina,
                        uint32_t retardo_ms, t_algoritmo_reemplazo algoritmo);

void memoria_destruir(void);

int memoria_crear_job(uint32_t jid);

int memoria_asignar(uint32_t jid, uint32_t tamanio, uint32_t* dir_logica_out);

int memoria_liberar(uint32_t jid, uint32_t dir_logica);

t_resultado_marco memoria_obtener_marco(uint32_t jid, uint32_t nro_pagina, uint32_t* marco_out);

int memoria_cargar_pagina(uint32_t jid, uint32_t nro_pagina);

void* memoria_leer(uint32_t jid, uint32_t dir_fisica, uint32_t tamanio);

int memoria_escribir(uint32_t jid, uint32_t dir_fisica, void* contenido, uint32_t tamanio);

void memoria_deslockear(uint32_t jid);

void memoria_finalizar_job(uint32_t jid);

void memoria_obtener_info(t_info_memoria* info);

t_list* memoria_listar_jobs(void);

uint32_t memoria_tam_pagina(void);

void consola_iniciar(void);

int servidor_escuchar(char* puerto);

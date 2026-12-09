#include "consola.h"
#include "filesystem.h"
#include <ctype.h>
#include <readline/readline.h>
#include <readline/history.h>
#include <commons/memory.h>

#define MAX_BYTES_WRITE 20


/* ===== CONVERSIONES ===== */

static bool texto_a_numero(char* texto, uint32_t* numero)
{
    if (string_is_empty(texto)) return false;
    for (int i = 0; texto[i] != '\0'; i++) {
        if (!isdigit((unsigned char) texto[i])) return false;
    }
    *numero = strtoul(texto, NULL, 10);
    return true;
}

static int hexa_a_bytes(char* hexa, uint8_t* bytes)
{
    int largo = strlen(hexa);
    if (largo == 0 || largo % 2 != 0 || largo > MAX_BYTES_WRITE * 2) return -1;

    for (int i = 0; i < largo; i++) {
        if (!isxdigit((unsigned char) hexa[i])) return -1;
    }
    for (int i = 0; i < largo / 2; i++) {
        char* par = string_substring(hexa, i * 2, 2);
        bytes[i] = strtoul(par, NULL, 16);
        free(par);
    }
    return largo / 2;
}


/* ===== COMANDOS ===== */

/* INFO */
static void comando_info(void)
{
    t_superbloque superbloque;
    fs_leer_superbloque(&superbloque);

    printf("Superbloque\n");
    printf("  Firma:                 %s\n", superbloque.firma);
    printf("  Tamaño de bloque:      %u bytes\n", superbloque.tam_bloque);
    printf("  Cantidad de bloques:   %u\n", superbloque.cant_bloques);
    printf("  Bloques de directorio: %u\n", superbloque.bloques_directorio);
}

/* LS [-a] */
static void comando_ls(bool incluir_libres)
{
    uint32_t cantidad;
    t_entrada_directorio* entradas = fs_leer_directorio(&cantidad);

    printf("Entrada | Estado  | Nombre                 | Tamaño (bytes) | Primer bloque\n");
    uint32_t ocupadas = 0;
    for (uint32_t i = 0; i < cantidad; i++) {
        t_entrada_directorio* entrada = &entradas[i];
        if (entrada->estado) ocupadas++;
        if (!entrada->estado && !incluir_libres) continue;

        printf("%7u | %-7s | %-22.22s | %14u | 0x%08X\n", i, entrada->estado ? "OCUPADA" : "LIBRE",
               entrada->nombre, entrada->tamanio, entrada->primer_bloque);
    }
    printf("Entradas ocupadas: %u de %u\n", ocupadas, cantidad);
    free(entradas);
}

/* CAT <CheckpointName> <cantBytes> */
static void comando_cat(char* nombre, char* texto_cantidad)
{
    uint32_t cantidad;
    if (!texto_a_numero(texto_cantidad, &cantidad)) {
        printf("CAT: <cantBytes> tiene que ser un número entero positivo\n");
        return;
    }

    void* contenido;
    uint32_t leidos;
    t_resultado_fs resultado = fs_cargar_checkpoint(nombre, cantidad, &contenido, &leidos);
    if (resultado != FS_OK) {
        printf("CAT %s: %s\n", nombre, fs_resultado_to_string(resultado));
        return;
    }

    char* dump = mem_hexstring(contenido, leidos);
    printf("%s - primeros %u bytes:%s\n", nombre, leidos, dump);
    free(dump);
    free(contenido);
}

/* WRITE <CheckpointName> <hexaContent> */
static void comando_write(char* nombre, char* hexa)
{
    char* hexa_sin_espacios = string_replace(hexa, " ", "");
    uint8_t bytes[MAX_BYTES_WRITE];
    int cantidad = hexa_a_bytes(hexa_sin_espacios, bytes);
    free(hexa_sin_espacios);

    if (cantidad == -1) {
        printf("WRITE: <hexaContent> tiene que ser de 1 a %d bytes en hexadecimal (ej: 48656C6C6F)\n", MAX_BYTES_WRITE);
        return;
    }

    t_resultado_fs resultado = fs_guardar_checkpoint(nombre, bytes, cantidad);
    printf("WRITE %s (%d bytes): %s\n", nombre, cantidad, fs_resultado_to_string(resultado));
}

/* RM <CheckpointName> */
static void comando_rm(char* nombre)
{
    uint32_t tamanio;
    printf("RM %s: %s\n", nombre, fs_resultado_to_string(fs_eliminar_checkpoint(nombre, &tamanio)));
}

static void mostrar_ayuda(void)
{
    printf("Comandos:\n"
           "  INFO                                  muestra el superbloque\n"
           "  LS [-a]                               lista los Checkpoints (-a incluye las entradas libres)\n"
           "  CAT <CheckpointName> <cantBytes>      muestra los primeros bytes en hexadecimal\n"
           "  WRITE <CheckpointName> <hexaContent>  escribe o crea un Checkpoint (hasta %d bytes)\n"
           "  RM <CheckpointName>                   borra un Checkpoint\n", MAX_BYTES_WRITE);
}


/* ===== INTÉRPRETE ===== */

static void ejecutar_comando(char* linea)
{
    char** partes = string_n_split(linea, 3, " ");
    int cantidad = string_array_size(partes);
    char* comando = partes[0];

    if (string_equals_ignore_case(comando, "INFO") && cantidad == 1)        comando_info();
    else if (string_equals_ignore_case(comando, "LS") && cantidad == 1)     comando_ls(false);
    else if (string_equals_ignore_case(comando, "LS") && cantidad == 2
             && strcmp(partes[1], "-a") == 0)                               comando_ls(true);
    else if (string_equals_ignore_case(comando, "CAT") && cantidad == 3)    comando_cat(partes[1], partes[2]);
    else if (string_equals_ignore_case(comando, "WRITE") && cantidad == 3)  comando_write(partes[1], partes[2]);
    else if (string_equals_ignore_case(comando, "RM") && cantidad == 2)     comando_rm(partes[1]);
    else mostrar_ayuda();

    string_array_destroy(partes);
}

void* consola_ejecutar(void* arg)
{
    char* linea;
    // readline atrapa SIGINT/SIGTERM y los atiende recién en el próximo Enter: sin esto Ctrl+C no corta el Storage
    rl_catch_signals = 0;
    while ((linea = readline("storage> ")) != NULL) {
        string_trim(&linea);
        if (!string_is_empty(linea)) {
            add_history(linea);
            ejecutar_comando(linea);
        }
        free(linea);
    }
    return NULL;
}

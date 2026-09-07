#include <utils/utils.h>

t_log * logger_placa;

int main(int argc, char* argv[]) {
    saludar("placa");
    iniciar_conexion_server();
    return 0;
}


void iniciar_conexion_server()
{
    pthread_t hilo_servidor;
	pthread_create(&hilo_servidor, NULL, (void*)canal_server, NULL);
    pthread_join(hilo_servidor, NULL);
}

void canal_server()
{
    fd_conexion_server = iniciar_servidor(NULL, "8080", logger_placa, "SERVIDOR");
    recibirHandshake(3, 1, fd_conexion_server);
    recibirHandshake(4, 1, fd_conexion_server);
}



#ifndef STRUCTURES_H
#define STRUCTURES_H

#define MAX_FILENAME 256
#define MAX_PROCESSES 10
#define SHM_SIZE 1024 * 1024 // 1MB shared memory
#define REQUEST_MSG_TYPE 1
#define RESPONSE_MSG_TYPE 2 // non utilizzato, per le risposte si usa il PID del client ma tenuto per ordine
#define ADMIN_MSG_TYPE 3

// Strutture per i messaggi
struct request_msg {
    long mtype;
    int client_pid;
    char filename[MAX_FILENAME];
    size_t file_size;
    int shm_id;
};

struct response_msg {
    long mtype;
    int client_pid;
    char hash[65]; // SHA-256 in formato esadecimale
    int status; // 0 = successo, -1 = errore
    char error_msg[128]; // Messaggio di errore dettagliato
};

struct admin_msg {
    long mtype;
    int command; // 1 = set max processes, 2 = get status
    int value;
};

#endif // STRUCTURES_H
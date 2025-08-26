#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/ipc.h>
#include <sys/msg.h>
#include <sys/shm.h>
#include <sys/sem.h>
#include <sys/wait.h>
#include <signal.h>
#include <openssl/sha.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include "structures.h"

// prova con le macro, informazioni reperite da distorbytes.com e microsoft learn
#define CHECK_IPC_ERROR(op, cleanup) \
    if ((op) == -1) { \
        perror(#op " failed"); \
        cleanup; \
        exit(1); \
    }

// Struttura per le richieste pendenti
struct waiting_request {
    struct request_msg req;
    struct waiting_request *next;
};

// Statistiche server
struct server_stats {
    int total_requests;
    int completed_requests;
};

// Variabili globali
int msg_queue_id;
int sem_id;
int max_processes = 5;
int active_processes = 0;
struct waiting_request *request_queue = NULL;
int shutdown_flag = 0;
struct server_stats stats = {0};

// Operazioni sui semafori
struct sembuf sem_wait = {0, -1, 0};
struct sembuf sem_signal = {0, 1, 0};

// funzione per creare l'impronta SHA-256 da file
int digest_file(const char *filename, uint8_t *hash) {
    SHA256_CTX ctx;
    SHA256_Init(&ctx);
    char buffer[32];
    int file = open(filename, O_RDONLY, 0);
    if (file == -1) {
        printf("ERROR: file %s does not exist\n", filename);
        return -1;
    }
    
    ssize_t bR;
    do {
        bR = read(file, buffer, 32);
        if (bR > 0) {
            SHA256_Update(&ctx, (uint8_t *)buffer, bR);
        } else if (bR < 0) {
            printf("ERROR: file reading on %s failed\n", filename);
            close(file);
            return -1;
        }
    } while (bR > 0);
    
    SHA256_Final(hash, &ctx);
    close(file);
    return 0;
}

// Funzione per ottenere la dimensione del file
size_t get_file_size(const char *filename) {
    int fd = open(filename, O_RDONLY);
    if (fd == -1) return 0;
    
    size_t size = lseek(fd, 0, SEEK_END);
    close(fd);
    return size;
}

// Funzione per inserire richiesta nella coda ordinata per dimensione file (SJF)
void insert_request_ordered(struct request_msg *req) {
    struct waiting_request *new_req = malloc(sizeof(struct waiting_request));
    if (!new_req) {
        printf("ERROR: memory allocation unable to insert the request\n");
        return;
    }
    
    new_req->req = *req;
    new_req->next = NULL;
    
    // Inserimento ordinato per dimensione file
    if (request_queue == NULL || req->file_size < request_queue->req.file_size) {
        new_req->next = request_queue;
        request_queue = new_req;
    } else {
        struct waiting_request *current = request_queue;
        while (current->next != NULL && current->next->req.file_size <= req->file_size) {
            current = current->next;
        }
        new_req->next = current->next;
        current->next = new_req;
    }
}

// funzione per estrarre la prossima richiesta dalla coda
struct request_msg* get_next_request() {
    if (request_queue == NULL) return NULL;
    
    struct waiting_request *first = request_queue;
    struct request_msg *req = malloc(sizeof(struct request_msg));
    if (!req) {
        printf("ERROR: memory allocation unable to retrieve the request\n");
        return NULL;
    }
    
    *req = first->req;
    request_queue = first->next;
    free(first);
    
    return req;
}

// funzione per contare richieste in attesa
int waiting_requests() {
    int count = 0;
    struct waiting_request *current = request_queue;
    while (current != NULL) {
        count++;
        current = current->next;
    }
    return count;
}

// funzione per processare la richiesta
void process_request(struct request_msg *req) {
    printf("Process %d \t file %s \t bytes %zu\n", getpid(), req->filename, req->file_size);
    
    struct response_msg response;
    response.mtype = req->client_pid; // mtype per rispondere al client
    response.client_pid = req->client_pid;
    response.status = -1;
    strcpy(response.error_msg, "");
    
    // Accesso alla memoria condivisa
    void *shm_ptr = shmat(req->shm_id, NULL, 0);
    if (shm_ptr == (void *)-1) {
        printf("ERROR: process %d failed to access shared memory\n", getpid());
        strcpy(response.error_msg, "ERROR: shared memory access failed\n");
        msgsnd(msg_queue_id, &response, sizeof(response) - sizeof(long), 0);
        exit(1);
    }
    
    // Calcola l'impronta SHA-256 direttamente dalla memoria condivisa
    uint8_t hash[32];
    SHA256_CTX ctx;
    SHA256_Init(&ctx);
    SHA256_Update(&ctx, (uint8_t *)shm_ptr, req->file_size);
    SHA256_Final(hash, &ctx);
    
    // Converti hash in stringa esadecimale
    char char_hash[65];
    for(int i = 0; i < 32; i++) {
        sprintf(char_hash + (i * 2), "%02x", hash[i]);
    }
    
    // Prepara risposta di successo
    response.status = 0;
    strcpy(response.hash, char_hash);
    
    // Invia risposta al client
    if (msgsnd(msg_queue_id, &response, sizeof(response) - sizeof(long), 0) == -1) {
        printf("ERROR: process %d failed to send response\n", getpid());
    } else {
        printf("Process %d \t file '%s', \t status completed\n", getpid(), req->filename);
    }
    
    shmdt(shm_ptr);
    exit(0);
}

// Gestore SIGCHLD per cleanup automatico processi terminati
void sigchld_handler(int sig) {
    int status;
    pid_t pid;
    
    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
        semop(sem_id, &sem_wait, 1); // lock
        active_processes--;
        
        if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
            stats.completed_requests++;
        else
            printf("ERROR: process %d termination not expected\n", pid);
        
        semop(sem_id, &sem_signal, 1); // unlock
    }
}

// Cleanup risorse IPC
void cleanup_ipc() {
    // Rimuovi coda messaggi
    if (msgctl(msg_queue_id, IPC_RMID, NULL) == -1) {
        printf("ERROR: failed to remove massage queue\n"); // per debug
    }
    
    // Rimuovi semaforo
    if (semctl(sem_id, 0, IPC_RMID) == -1) {
        printf("ERROR: failed to remove semaphore\n"); // per debug
    }
    
    // Libera memoria delle richieste pendenti
    while (request_queue != NULL) {
        struct waiting_request *temp = request_queue;
        request_queue = request_queue->next;
        free(temp);
    }
}

// Gestore dei segnali per shutdown pulito
void signal_handler(int sig) {
    shutdown_flag = 1;

    while (active_processes > 0) {
        pause(); // Attendi SIGCHLD
    }
    
    cleanup_ipc();
    printf("Thank you for using the SHA-256 Server\n");
}

// Funzione per gestire messaggi amministrativi
void handle_admin_message(struct admin_msg *admin) {
    if (admin->command == 1) { // set max processes
        semop(sem_id, &sem_wait, 1); // lock
        max_processes = admin->value;
        printf("New maximum processes number set to %d", max_processes);
        semop(sem_id, &sem_signal, 1); // unlock
    } else if (admin->command == 2) { // get status
        semop(sem_id, &sem_wait, 1); // lock
        
        int waiting_count = waiting_requests();
        
        printf("\n------------------------------------------------------------------------------------------\n");
        printf("SHA-256 Server Status\n");
        printf(" - Active processes: %d\n", active_processes);
        printf(" - Waiting requests: %d\n", waiting_count);
        printf(" - maximum concurrent processes: %d\n", max_processes);
        printf("------------------------------------------------------------------------------------------\n\n");
        
        semop(sem_id, &sem_signal, 1); // unlock
    }
}

// Funzione per inviare errore al client
void send_error_response(int client_pid, const char* error_msg) {
    struct response_msg response;
    response.mtype = client_pid; // mtype per rispondere al client
    response.client_pid = client_pid;
    response.status = -1;
    strcpy(response.hash, "ERROR");
    strncpy(response.error_msg, error_msg, sizeof(response.error_msg) - 1);
    response.error_msg[sizeof(response.error_msg) - 1] = '\0';
    
    msgsnd(msg_queue_id, &response, sizeof(response) - sizeof(long), 0);
}

int main() { 
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);
    signal(SIGCHLD, sigchld_handler);
    
    key_t msg_key = ftok(".", 'M');
    CHECK_IPC_ERROR((msg_queue_id = msgget(msg_key, IPC_CREAT | 0666)), NULL);
    
    key_t sem_key = ftok(".", 'S'); // per sincornizzare
    CHECK_IPC_ERROR((sem_id = semget(sem_key, 1, IPC_CREAT | 0666)), msgctl(msg_queue_id, IPC_RMID, NULL));
    
    CHECK_IPC_ERROR(semctl(sem_id, 0, SETVAL, 1), cleanup_ipc());
    
    printf("Message Queue ID: %d, Semaphore ID: %d\n", msg_queue_id, sem_id); // per debug
    
    while (!shutdown_flag) {
        struct admin_msg admin;
        if (msgrcv(msg_queue_id, &admin, sizeof(admin) - sizeof(long), ADMIN_MSG_TYPE, IPC_NOWAIT) > 0) {
            handle_admin_message(&admin);
        }
        
        struct request_msg request;
        if (msgrcv(msg_queue_id, &request, sizeof(request) - sizeof(long), REQUEST_MSG_TYPE, IPC_NOWAIT) > 0) {
            
            printf("New request \t file %s \t client %d\n", request.filename, request.client_pid);
            
            stats.total_requests++;
            
            if (request.file_size == 0) {
                printf("ERROR: the file %s is empty\n", request.filename);
                send_error_response(request.client_pid, "ERROR: file is empty\n");
                continue;
            }
            
            if (request.file_size > SHM_SIZE) {
                printf("ERROR: file %s too large (%zu bytes, max %d)\n", request.filename, request.file_size, SHM_SIZE);
                send_error_response(request.client_pid, "ERROR: file too large");
                continue;
            }
            
            semop(sem_id, &sem_wait, 1); // lock
            insert_request_ordered(&request);
            semop(sem_id, &sem_signal, 1); // unlock
        }

        // controlla se ci sono processi attivi e se è possibile avviarne di nuovi
        semop(sem_id, &sem_wait, 1); // lock
        
        if (active_processes < max_processes) {
            struct request_msg *next_req = get_next_request();
            if (next_req != NULL) {
                active_processes++;
                semop(sem_id, &sem_signal, 1); // unlock
                
                pid_t worker_pid = fork();
                if (worker_pid == 0) // figlio
                    process_request(next_req);
                else if (worker_pid > 0) // padre
                    free(next_req);
                else {
                    // Errore fork
                    printf("ERROR: fork failed, code %s\n", strerror(errno));
                    semop(sem_id, &sem_wait, 1); // lock
                    active_processes--;
                    semop(sem_id, &sem_signal, 1); // unlock
                    free(next_req);
                }
            } else {
                semop(sem_id, &sem_signal, 1); // unlock
            }
        } else {
            semop(sem_id, &sem_signal, 1); // unlock
        }
        
        usleep(100000); // delay per evitare busy waiting
    }
    
    return 0;
}
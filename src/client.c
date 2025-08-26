#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/ipc.h>
#include <sys/msg.h>
#include <sys/shm.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <sys/stat.h>
#include "structures.h"

// come nel caso della macro CHECK_IPC_ERROR nel server, ma per errori generici
// informazioni reperite da distorbytes.com e microsoft learn
#define CHECK_ERROR(condition, message, cleanup) \
    if (condition) { \
        printf(message); \
        cleanup; \
        exit(1); \
    }

// Funzione per ottenere la dimensione del file
size_t get_file_size(const char *filename) {
    struct stat st;
    if (stat(filename, &st) == 0) {
        return st.st_size;
    }
    return 0;
}

// Funzione per verificare se il file è leggibile
int is_file_readable(const char *filename) {
    return access(filename, R_OK) == 0;
}

// Funzione per ottenere il path assoluto del file
char* get_absolute_path(const char *filename) {
    char *abs_path = realpath(filename, NULL);
    return abs_path; // Caller deve fare free()
}

// Cleanup function
void cleanup_resources(void *shm_ptr, int shm_id) {
    if (shm_ptr && shm_ptr != (void *)-1) {
        if (shmdt(shm_ptr) == -1) {
            printf("ERROR: shmdt failed\n");
        }
    }
    
    if (shm_id != -1) {
        if (shmctl(shm_id, IPC_RMID, NULL) == -1) {
            printf("ERROR: shmctl IPC_RMID failed\n");
        }
    }
}

int main(int argc, char *argv[]) {
    if (argc != 2) {
        printf("Usage: %s <filename>\n", argv[0]);
        exit(1);
    }
    
    char *filename = argv[1];
    void *shm_ptr = NULL;
    int shm_id = -1;
    
    // Verifica esistenza e leggibilità file
    if (!is_file_readable(filename)) {
        printf("ERROR: file '%s' does not exist\n", filename);
        exit(1);
    }
    
    // path assoluto per evitare problemi relativi
    // in alcuni casi il path relativo non ha funzionato per via delle partizioni di memoria del disco su cui era salvato il file
    char *abs_filename = get_absolute_path(filename);
    if (!abs_filename) {
        printf("ERROR: cannot find absolute path for '%s'\n", filename);
        exit(1);
    }
    
    if (strlen(abs_filename) >= MAX_FILENAME) {
        printf("ERROR: file name too long\n");
        free(abs_filename);
        exit(1);
    }
    
    // controllo dimensione file
    size_t file_size = get_file_size(abs_filename);
    if (file_size == 0) {
        printf("ERROR: file is empty\n");
        free(abs_filename);
        exit(1);
    } else if (file_size > SHM_SIZE) {
        printf("ERROR: the file must be smaller than %d", SHM_SIZE);
        free(abs_filename);
        exit(1);
    }
    
    // coda di messaggi
    key_t msg_key = ftok(".", 'M');
    int msg_queue_id = msgget(msg_key, 0666);
    CHECK_ERROR(msg_queue_id == -1, "ERROR: msgget failed, check if the server is on\n", free(abs_filename));
    /* 
    if (msg_queue_id == -1) {
        printf("ERROR: msgget failed, code %s\n", strerror(errno));
        free(abs_filename);
        exit(1);
    }
    */
    
    // memoria condivisa
    key_t shm_key = ftok(abs_filename, getpid());
    shm_id = shmget(shm_key, SHM_SIZE, IPC_CREAT | 0666);
    CHECK_ERROR(shm_id == -1, "ERROR: shmget failed\n", free(abs_filename));
    /*    
    if (shm_id == -1) {
        printf("ERROR: shmget failed, code %s\n", strerror(errno));
        free(abs_filename);
        exit(1);
    }
    */
    
    shm_ptr = shmat(shm_id, NULL, 0);
    CHECK_ERROR(shm_ptr == (void *)-1, "ERROR: shmat failed\n", free(abs_filename); shmctl(shm_id, IPC_RMID, NULL));
    /*    
    if (shm_ptr == (void *)-1) {
        printf("ERROR: shmat failed, code %s\n", strerror(errno));
        free(abs_filename);
        shmctl(shm_id, IPC_RMID, NULL);
        exit(1);
    }
    */

    // lettura file
    int fd = open(abs_filename, O_RDONLY);
    CHECK_ERROR(fd == -1, "ERROR: cannot open file\n", free(abs_filename); cleanup_resources(shm_ptr, shm_id));
    /*    
    if (fd == -1) {
        printf("ERROR: cannot open file '%s', code %s\n", abs_filename, strerror(errno));
        free(abs_filename);
        cleanup_resources(shm_ptr, shm_id);
        exit(1);
    }
    */
    
    ssize_t total_read = 0;
    ssize_t bytes_read;
    char *buffer_ptr = (char *)shm_ptr;
    
    // lettura file in chunks per gestire file grandi
    while (total_read < file_size) {
        bytes_read = read(fd, buffer_ptr + total_read, (file_size - total_read > 8192) ? 8192 : (file_size - total_read));
        
        if (bytes_read == -1) {
            close(fd);
            printf("ERROR: impossible to read the file '%s'", abs_filename);
            free(abs_filename);
            cleanup_resources(shm_ptr, shm_id);
            exit(1);
        } else if (bytes_read == 0) {
            break;
        }
        
        total_read += bytes_read;
    }
    
    close(fd);
    
    if (total_read != file_size) {
        printf("ERROR: something went wrong reading the file at %zd/%zu bytes\n", total_read, file_size);
        free(abs_filename);
        cleanup_resources(shm_ptr, shm_id);
        exit(1);
    }
    
    printf("File '%s' loaded into shared memory (%zu bytes)\n", abs_filename, file_size);
    
    // messaggio di richiesta
    struct request_msg request;
    request.mtype = REQUEST_MSG_TYPE;
    request.client_pid = getpid();
    strncpy(request.filename, abs_filename, MAX_FILENAME - 1);
    request.filename[MAX_FILENAME - 1] = '\0'; // carattere di terminazione del file
    request.file_size = file_size;
    request.shm_id = shm_id;
    
    // invia richiesta al server
    CHECK_ERROR(msgsnd(msg_queue_id, &request, sizeof(request) - sizeof(long), 0) == -1, "ERROR: failed to send request to server\n", free(abs_filename); cleanup_resources(shm_ptr, shm_id));
    
    struct response_msg response;
    ssize_t msg_size = msgrcv(msg_queue_id, &response, sizeof(response) - sizeof(long), getpid(), 0);

    CHECK_ERROR(msg_size == -1, "ERROR: failed to receive response from server\n", free(abs_filename); cleanup_resources(shm_ptr, shm_id));
    
    // stampa risposta
    printf("\n\n---------------------------------------------------------------------\n");
    printf("Response From SHA-256 Server\n");
    
    if (response.status == 0) {
        printf(" - File: %-66s\n", filename);
        printf(" - Size: %-66zu bytes\n", file_size);
        printf(" - SHA-256: %-62s\n", response.hash);
    } else {
        printf(" - File: %-66s\n", filename);
        printf(" - Size: %-66zu bytes\n", file_size);
        if (strlen(response.error_msg) > 1)
            printf("ERROR: %-65s\n", response.error_msg);
        else
            printf("ERROR: server could not process the file %-31s\n", "");
    }
    
    printf("---------------------------------------------------------------------\n\n");
    
    // cleanup
    free(abs_filename);
    cleanup_resources(shm_ptr, shm_id);
    
    if (response.status == 0) {
        printf("Hash calculation completed successfully\n");
        return 0;
    } else {
        printf("ERROR: hash calculation failed\n");
        return 1;
    }
}

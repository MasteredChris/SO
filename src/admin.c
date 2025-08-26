#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/ipc.h>
#include <sys/msg.h>
#include <errno.h>
#include "structures.h"

void print_commands() {
    printf("\n-----------------------------------------------------------------------------------------\n");
    printf("SHA-256 Admin\n");
    printf("Commands:\n");
    printf("\t - New maximum concurrent processes  -->  admin setmax [value]\n");
    printf("\t - Get the server status  -->  admin status\n");
    printf("Note: the 'admin' call must be done with the path to the 'admin' executable\n");
    printf("Note: the new max concurrent processes value must be between 1 and %d\n", MAX_PROCESSES); // max = 10
    printf("-------------------------------------------------------------------------------------------\n\n");
}

int send_command(int msg_queue_id, int command, int value) {
    struct admin_msg admin;
    admin.mtype = ADMIN_MSG_TYPE; // 3
    admin.command = command;
    admin.value = value;
    
    if (msgsnd(msg_queue_id, &admin, sizeof(admin) - sizeof(long), 0) == -1) {
        printf("ERROR: failed to send the command, code %s", strerror(errno));
        return -1;
    }
    
    return 0;
}

void print_response(const char* command, int value) {  
    if (strcmp(command, "status") == 0) {
        printf("\nStatus request sent successfully, check the server output\n");
    } else if (strcmp(command, "setmax") == 0) {
        printf("\nThe value for the maximum concurrent processes has been updated, the new value is %d\n", value);
        printf("If the new value is lower than the previous, the server has to wait for old processes to finish for the complete updated queue\n\n");
    }
}

int main(int argc, char *argv[]) {
    if (argc < 2) {
        print_commands(argv[0]);
        exit(1);
    }
    
    // Connetti alla coda di messaggi
    key_t msg_key = ftok(".", 'M'); // uso M come project id
    int msg_queue_id = msgget(msg_key, 0666);
    if (msg_queue_id == -1) {
        printf("ERROR: can't reach the server\n");
        exit(1);
    }
    
    printf("Connected to server on the message queue %d\n", msg_queue_id);
    
    if (strcmp(argv[1], "status") == 0) {
        if (send_command(msg_queue_id, 2, 0) == 0) {
            print_response("status", 0);
        } else {
            exit(1);
        }
        
    } else if (strcmp(argv[1], "setmax") == 0) {
        if (argc != 3) {
            printf("ERROR: setmax needs and integer argument\n");
            exit(1);
        }
        
        char *endptr;
        long max_processes_long = strtol(argv[2], &endptr, 10); // converto da stringa a long
        
        if (endptr == argv[2] || *endptr != '\0') { // controllo se effettivamente ha letto giusto
            printf("ERROR: invalid number '%s'", argv[2]);
            exit(1);
        }
        if (max_processes_long < 1 || max_processes_long > MAX_PROCESSES) {
            printf("ERROR: the maximum concurrent processes value must be between 1 and %d\n", MAX_PROCESSES);
            exit(1);
        }

        int max_processes = (int)max_processes_long; // non dovrebbe mai fallire perché dentro i limiti
        
        if (send_command(msg_queue_id, 1, max_processes) == 0) {
            print_response("setmax", max_processes);
        } else {
            exit(1);
        }
        
    } else if (strcmp(argv[1], "help") == 0 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "?") == 0) {
        // in caso serva aiuto per i comandi
        print_commands();
        
    } else {
        printf("ERROR: '%s' is not an admin command", argv[1]);
        print_commands();
        exit(1);
    }
    
    return 0;
}
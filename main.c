#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <signal.h>
#include <pthread.h>
#include <time.h>
#include <errno.h>

#define PORT 8080
#define BUFFER_SIZE 1024
#define MAX_THREADS 100  // Maximum concurrent connections
#define RESPONSE_502 \
"HTTP/1.1 502 Bad Gateway\r\n" \
"Server: nginx/1.18.0\r\n" \
"Date: %s\r\n" \
"Content-Type: text/html\r\n" \
"Content-Length: 194\r\n" \
"Connection: close\r\n" \
"\r\n" \
"<html><head><title>502 Bad Gateway</title></head>\n" \
"<body>\n" \
"<center><h1>502 Bad Gateway</h1></center>\n" \
"<hr><center>nginx/1.18.0</center>\n" \
"</body></html>\n"

// Global server socket file descriptor
static int server_fd = -1;

// Thread argument structure
typedef struct {
    int client_socket;
    struct sockaddr_in client_addr;
} ThreadArgs;

/**
 * @brief Cleanup handler for thread resources
 * @param arg Client socket file descriptor
 */
void thread_cleanup_handler(void *arg) {
    int client_socket = *(int *)arg;
    if (client_socket != -1) {
        close(client_socket);
        printf("Thread cleaned up: closed client socket %d\n", client_socket);
    }
}

/**
 * @brief Signal handler for graceful server shutdown
 * @param sig Signal number
 */
void handle_shutdown(int sig) {
    if (server_fd != -1) {
        close(server_fd);
        printf("\nServer shutdown gracefully on port %d\n", PORT);
    }
    exit(EXIT_SUCCESS);
}

/**
 * @brief Thread worker function to handle client requests
 * @param arg ThreadArgs structure containing client connection info
 * @return NULL on completion
 */
void *handle_client(void *arg) {
    ThreadArgs *args = (ThreadArgs *)arg;
    int client_socket = args->client_socket;
    struct sockaddr_in client_addr = args->client_addr;
    char buffer[BUFFER_SIZE] = {0};
    char response[1024] = {0};
    char date_str[64] = {0};
    
    // --- Critical Fix: pthread_cleanup_push/pop must be in same code block ---
    int cleanup_fd = client_socket;
    pthread_cleanup_push(thread_cleanup_handler, &cleanup_fd);

    printf("New connection from %s:%d (Thread ID: %lu)\n", 
           inet_ntoa(client_addr.sin_addr), 
           ntohs(client_addr.sin_port),
           pthread_self());

    // Read HTTP request from client
    ssize_t valread = read(client_socket, buffer, BUFFER_SIZE - 1);
    if (valread < 0) {
        fprintf(stderr, "Failed to read from client %s:%d: %s\n",
                inet_ntoa(client_addr.sin_addr),
                ntohs(client_addr.sin_port),
                strerror(errno));
        goto cleanup;  // Jump to cleanup block instead of returning directly
    }
    buffer[valread] = '\0';  // Null-terminate the request buffer

    // Check if request is GET /
    if (strstr(buffer, "GET / ") != NULL) {
        // Generate HTTP Date header in GMT format
        time_t now = time(NULL);
        struct tm tm = *gmtime(&now);
        strftime(date_str, sizeof(date_str), "%a, %d %b %Y %H:%M:%S GMT", &tm);

        // Format 502 response with dynamic date
        snprintf(response, sizeof(response), RESPONSE_502, date_str);
        
        // Send response to client
        ssize_t bytes_sent = send(client_socket, response, strlen(response), 0);
        if (bytes_sent < 0) {
            fprintf(stderr, "Failed to send 502 response to %s:%d: %s\n",
                    inet_ntoa(client_addr.sin_addr),
                    ntohs(client_addr.sin_port),
                    strerror(errno));
        } else {
            printf("Sent 502 Bad Gateway to %s:%d (Bytes: %zd)\n",
                   inet_ntoa(client_addr.sin_addr),
                   ntohs(client_addr.sin_port),
                   bytes_sent);
        }
    } else {
        // Send 404 Not Found for other paths
        const char *response_404 = 
            "HTTP/1.1 404 Not Found\r\n"
            "Connection: close\r\n"
            "Content-Length: 0\r\n\r\n";
        
        ssize_t bytes_sent = send(client_socket, response_404, strlen(response_404), 0);
        if (bytes_sent < 0) {
            fprintf(stderr, "Failed to send 404 response to %s:%d: %s\n",
                    inet_ntoa(client_addr.sin_addr),
                    ntohs(client_addr.sin_port),
                    strerror(errno));
        } else {
            printf("Sent 404 Not Found to %s:%d (Bytes: %zd)\n",
                   inet_ntoa(client_addr.sin_addr),
                   ntohs(client_addr.sin_port),
                   bytes_sent);
        }
    }

cleanup:
    // --- Critical Fix: pthread_cleanup_pop must be paired with push in same block ---
    pthread_cleanup_pop(1);
    free(args);
    return NULL;
}

/**
 * @brief Initialize server socket and listen for connections
 * @return 0 on success, -1 on failure
 */
int initialize_server() {
    struct sockaddr_in server_addr;
    int opt = 1;

    // Create socket file descriptor
    if ((server_fd = socket(AF_INET, SOCK_STREAM, 0)) == 0) {
        perror("socket creation failed");
        return -1;
    }

    // Set socket options to reuse port and address
    if (setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR | SO_REUSEPORT, &opt, sizeof(opt))) {
        perror("setsockopt failed");
        close(server_fd);
        return -1;
    }

    // Configure server address structure
    server_addr.sin_family = AF_INET;
    server_addr.sin_addr.s_addr = INADDR_ANY;  // Listen on all interfaces
    server_addr.sin_port = htons(PORT);

    // Bind socket to port 8080
    if (bind(server_fd, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
        perror("bind failed");
        close(server_fd);
        return -1;
    }

    // Start listening for incoming connections
    if (listen(server_fd, MAX_THREADS) < 0) {
        perror("listen failed");
        close(server_fd);
        return -1;
    }

    printf("Server initialized successfully on port %d\n", PORT);
    printf("Maximum concurrent connections: %d\n", MAX_THREADS);
    return 0;
}

int main(int argc, char const *argv[]) {
    // Register signal handlers for graceful shutdown
    signal(SIGINT, handle_shutdown);
    signal(SIGTERM, handle_shutdown);

    // Initialize server socket
    if (initialize_server() != 0) {
        fprintf(stderr, "Server initialization failed\n");
        exit(EXIT_FAILURE);
    }

    printf("Server listening on http://0.0.0.0:%d/\n", PORT);
    printf("Press Ctrl+C to shutdown server\n");

    while (1) {
        ThreadArgs *args = malloc(sizeof(ThreadArgs));
        if (!args) {
            perror("malloc failed for thread arguments");
            sleep(1);  // Prevent tight loop on memory exhaustion
            continue;
        }

        socklen_t addr_len = sizeof(args->client_addr);
        // Accept incoming client connection
        args->client_socket = accept(server_fd, (struct sockaddr *)&args->client_addr, &addr_len);
        if (args->client_socket < 0) {
            perror("accept failed");
            free(args);
            continue;
        }

        // Create thread to handle client request
        pthread_t thread_id;
        if (pthread_create(&thread_id, NULL, handle_client, (void *)args) != 0) {
            perror("pthread_create failed");
            close(args->client_socket);
            free(args);
            continue;
        }

        // Detach thread to automatically release resources on exit
        pthread_detach(thread_id);
    }

    return 0;
}

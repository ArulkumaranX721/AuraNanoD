#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <conio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEFAULT_PORT 5050
#define LINE_SIZE 512
#define COMMAND_SIZE 480
#define MAX_RESULT_SIZE (1024u * 1024u)

static int send_all(SOCKET server, const char *data, size_t length)
{
    size_t sent = 0;
    while (sent < length)
    {
        int chunk = (length - sent > 0x7fffffffU)
                    ? 0x7fffffff : (int)(length - sent);
        int result = send(server, data + sent, chunk, 0);
        if (result <= 0)
            return 0;
        sent += (size_t)result;
    }
    return 1;
}

static int send_line(SOCKET server, const char *text)
{
    return send_all(server, text, strlen(text)) &&
           send_all(server, "\n", 1);
}

static int receive_line(SOCKET server, char *buffer, size_t capacity)
{
    size_t used = 0;
    if (capacity < 2)
        return 0;

    for (;;)
    {
        char ch;
        int result = recv(server, &ch, 1, 0);
        if (result <= 0)
            return 0;
        if (ch == '\r')
            continue;
        if (ch == '\n')
        {
            buffer[used] = '\0';
            return 1;
        }
        if (used + 1 >= capacity)
        {
            buffer[0] = '\0';
            return 0;
        }
        buffer[used++] = ch;
    }
}

static int receive_exact(SOCKET server, char *buffer, size_t length)
{
    size_t received = 0;
    while (received < length)
    {
        int chunk = (length - received > 0x7fffffffU)
                    ? 0x7fffffff : (int)(length - received);
        int result = recv(server, buffer + received, chunk, 0);
        if (result <= 0)
            return 0;
        received += (size_t)result;
    }
    return 1;
}

static int receive_response(SOCKET server)
{
    char header[LINE_SIZE];
    unsigned long length;
    char *end = NULL;
    char *payload;

    if (!receive_line(server, header, sizeof(header)))
        return 0;

    if (strncmp(header, "RESULT ", 7) != 0)
    {
        puts(header);
        return 1;
    }

    length = strtoul(header + 7, &end, 10);
    if (end == header + 7 || *end != '\0' || length > MAX_RESULT_SIZE)
    {
        puts("Invalid SQL response header.");
        return 0;
    }

    payload = (char *)malloc((size_t)length + 1u);
    if (!payload)
    {
        puts("Not enough memory to receive SQL result.");
        return 0;
    }

    if (length && !receive_exact(server, payload, (size_t)length))
    {
        free(payload);
        return 0;
    }

    payload[length] = '\0';
    if (length)
        fwrite(payload, 1, (size_t)length, stdout);
    else
        puts("SQL completed. No output was produced.");

    free(payload);
    return 1;
}

static int read_password(char *password, size_t capacity)
{
    size_t used = 0;
    printf("Password: ");

    for (;;)
    {
        int ch = _getch();
        if (ch == '\r' || ch == '\n')
        {
            putchar('\n');
            break;
        }
        if (ch == 3)
        {
            password[0] = '\0';
            return 0;
        }
        if (ch == '\b')
        {
            if (used)
            {
                --used;
                password[used] = '\0';
                printf("\b \b");
            }
            continue;
        }
        if (ch == 0 || ch == 224)
        {
            (void)_getch();
            continue;
        }
        if (ch >= 32 && ch <= 126 && used + 1 < capacity)
        {
            password[used++] = (char)ch;
            putchar('*');
        }
    }
    password[used] = '\0';
    return 1;
}

static void secure_clear(char *value, size_t size)
{
    volatile char *p = value;
    while (size--)
        *p++ = '\0';
}

static int is_simple_command(const char *command)
{
    return _stricmp(command, "PING") == 0 ||
           _stricmp(command, "INFO") == 0 ||
           _stricmp(command, "QUIT") == 0;
}

int main(int argc, char *argv[])
{
    WSADATA wsa;
    SOCKET server = INVALID_SOCKET;
    struct sockaddr_in address;
    char buffer[LINE_SIZE];
    char username[64] = "";
    char password[256] = "";
    char request[LINE_SIZE];
    char command[COMMAND_SIZE];
    unsigned short port = DEFAULT_PORT;
    int authenticated = 0;
    int exit_code = 1;

    if (argc < 2)
    {
        printf("Usage: Client.exe <server-ip> [port]\n");
        printf("Example: Client.exe 10.209.78.157 5050\n");
        return 1;
    }

    if (argc >= 3)
    {
        char *end = NULL;
        long value = strtol(argv[2], &end, 10);
        if (end == argv[2] || *end != '\0' || value < 1 || value > 65535)
        {
            puts("Invalid port number.");
            return 1;
        }
        port = (unsigned short)value;
    }

    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
    {
        puts("Winsock initialization failed.");
        return 1;
    }

    server = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (server == INVALID_SOCKET)
    {
        printf("Socket creation failed: %d\n", WSAGetLastError());
        WSACleanup();
        return 1;
    }

    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(port);

    if (InetPtonA(AF_INET, argv[1], &address.sin_addr) != 1)
    {
        puts("Invalid IPv4 address.");
        goto cleanup;
    }

    printf("Connecting to %s:%u...\n", argv[1], (unsigned)port);
    if (connect(server, (struct sockaddr *)&address, sizeof(address)) == SOCKET_ERROR)
    {
        printf("Connection failed: %d\n", WSAGetLastError());
        goto cleanup;
    }
    puts("Connected to LuraXDB server.\n");

    if (!receive_line(server, buffer, sizeof(buffer)))
        goto connection_lost;
    puts(buffer);
    if (!receive_line(server, buffer, sizeof(buffer)))
        goto connection_lost;
    puts(buffer);

    for (int attempt = 1; attempt <= 3; ++attempt)
    {
        printf("\nUsername: ");
        if (!fgets(username, sizeof(username), stdin))
            goto cleanup;
        username[strcspn(username, "\r\n")] = '\0';

        if (!username[0] || strchr(username, ' '))
        {
            puts("Enter a valid username.");
            continue;
        }

        secure_clear(password, sizeof(password));
        if (!read_password(password, sizeof(password)))
            goto cleanup;

        if (snprintf(request, sizeof(request), "AUTH %s %s", username, password)
            >= (int)sizeof(request))
        {
            puts("Login request is too long.");
            secure_clear(password, sizeof(password));
            continue;
        }
        secure_clear(password, sizeof(password));

        if (!send_line(server, request))
            goto connection_lost;
        secure_clear(request, sizeof(request));

        if (!receive_line(server, buffer, sizeof(buffer)))
            goto connection_lost;
        puts(buffer);

        if (strcmp(buffer, "AUTH OK") == 0)
        {
            authenticated = 1;
            break;
        }
        if (strcmp(buffer, "AUTH DENIED") == 0)
            break;
    }

    if (!authenticated)
    {
        puts("\nRemote login failed.");
        goto cleanup;
    }

    if (!receive_line(server, buffer, sizeof(buffer)))
        goto connection_lost;
    puts(buffer);

    puts("\nLuraXDB Sprint 24 Remote Client");
    puts("Enter SQL statements or PING, INFO, QUIT.");
    puts("SQL results are displayed in this client window.");

    for (;;)
    {
        printf("\nLuraXDB-Client> ");
        if (!fgets(command, sizeof(command), stdin))
            break;

        if (!strchr(command, '\n') && !feof(stdin))
        {
            int ch;
            while ((ch = getchar()) != '\n' && ch != EOF)
                ;
            printf("Command is too long. Maximum is %d characters.\n", COMMAND_SIZE - 1);
            continue;
        }

        command[strcspn(command, "\r\n")] = '\0';
        if (!command[0])
            continue;

        if (is_simple_command(command))
        {
            if (!send_line(server, command))
                goto connection_lost;
        }
        else
        {
            if (snprintf(request, sizeof(request), "SQL %s", command)
                >= (int)sizeof(request))
            {
                puts("SQL request is too long.");
                continue;
            }
            if (!send_line(server, request))
                goto connection_lost;
            secure_clear(request, sizeof(request));
        }

        if (!receive_response(server))
            goto connection_lost;

        if (_stricmp(command, "QUIT") == 0)
            break;
    }

    exit_code = 0;
    goto cleanup;

connection_lost:
    puts("\nConnection to server was lost.");

cleanup:
    secure_clear(password, sizeof(password));
    secure_clear(request, sizeof(request));
    if (server != INVALID_SOCKET)
    {
        shutdown(server, SD_BOTH);
        closesocket(server);
    }
    WSACleanup();
    return exit_code;
}

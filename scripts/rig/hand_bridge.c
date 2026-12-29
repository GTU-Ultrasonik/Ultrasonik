/* Hand mode bridge: M2 (--hand) sends the height of the hand by UDP, this program passes it to M3 as "hedef <cm>".
 * Build: gcc -O2 -Wall -o hand_bridge hand_bridge.c      Run: ./hand_bridge /dev/ttyUSB0 */
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* height in cm from {"cmd":"set","param":"centre_mm","value":523}, or -1 */
static int target_cm(const char *json)
{
    if (!strstr(json, "\"centre_mm\"")) return -1;
    const char *p = strstr(json, "\"value\"");
    if (!p || !(p = strchr(p, ':'))) return -1;
    char *end;
    const double mm = strtod(p + 1, &end);
    if (end == p + 1 || !(mm >= 0.0 && mm <= 1000.0)) return -1;
    const int cm = (int)(mm / 10.0 + 0.5);
    return cm < 15 ? 15 : cm > 80 ? 80 : cm; /* what M3 accepts */
}

int main(int argc, char **argv)
{
    const char *port = argc > 1 ? argv[1] : "/dev/ttyUSB0";
    const int out = open(port, O_WRONLY | O_NOCTTY);
    if (out < 0) { perror(port); return 1; }
    const int in = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(5006);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); /* only programs on this computer */
    if (in < 0 || bind(in, (struct sockaddr *)&a, sizeof a) < 0) { perror("UDP 5006 (M4 or another bridge running?)"); return 1; }
    printf("El koprusu hazir: %s. Durdurmak icin Ctrl+C\n", port);
    int last = -1;
    for (;;) {
        char json[1024], line[32];
        const ssize_t n = recv(in, json, sizeof json - 1, 0);
        if (n <= 0) continue;
        json[n] = 0;
        const int cm = target_cm(json);
        if (cm < 0) continue;
        /* the line break in front ends whatever M3 has read from the height frames */
        const int len = snprintf(line, sizeof line, "\nhedef %d\n", cm);
        if (write(out, line, (size_t)len) != len) { perror(port); return 1; }
        if (cm != last) printf("el -> hedef %d cm\n", cm);
        fflush(stdout);
        last = cm;
    }
}

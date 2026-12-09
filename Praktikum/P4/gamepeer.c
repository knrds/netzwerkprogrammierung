#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "wrapper.h"
#include "4clib.h"
#include "cblib.h"

#define ACK_TIMEOUT 1000
#define MAX_RETRIES 5
#define HEARTBEAT_INTERVAL 5000
#define MAX_MISSED_HEARTBEATS 3
#define MAX_MOVES (NUMBER_OF_ROWS * NUMBER_OF_COLUMNS)

/* Protocol message types and error codes. */
enum message_type { MOVE = 0, ACK, HEARTBEAT, HEARTBEAT_RESPONSE, ERROR };
enum error_code { INVALID_TYPE = 1, INVALID_LENGTH, INVALID_MOVE };
enum state { MY_TURN, WAIT_ACK, WAIT_MOVE, GAME_OVER };

static enum state state;
static int fd, player;
static int ack_timeout = 1000;

/* One sequence number for both players, starting at 1. */
static uint32_t next_seq = 0, pending_seq;
static uint8_t pending_move[12];
static uint8_t remote_columns[MAX_MOVES];

static int retries;
static struct timer *ack_timer;

static uint32_t heartbeat_id;
static int heartbeat_pending, missed_heartbeats;
static struct timer *heartbeat_timer;

/* ---------- Socket setup ---------- */

static void setup_socket(const char *local, const char *ip, const char *remote)
{
    struct sockaddr_in local_addr = {0}, peer_addr = {0};

    fd = Socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);

#ifdef __FreeBSD__
    local_addr.sin_len = sizeof local_addr;
    peer_addr.sin_len = sizeof peer_addr;
#endif

    local_addr.sin_family = AF_INET;
    local_addr.sin_port = htons(port(local));
    local_addr.sin_addr.s_addr = htonl(INADDR_ANY);

    Bind(fd, (struct sockaddr *)&local_addr, sizeof local_addr);

    peer_addr.sin_family = AF_INET;
    peer_addr.sin_port = htons(port(remote));
    Inet_pton(AF_INET, ip, &peer_addr.sin_addr); 

    Connect(fd, (struct sockaddr *)&peer_addr, sizeof peer_addr);
}

/* ---------- Serialization ---------- */
// Schreiben von Zahlen in den Netzwerkpuffer

static void put16(uint8_t *p, uint16_t v)
{
    v = htons(v);
    memcpy(p, &v, sizeof v);
}

static void put32(uint8_t *p, uint32_t v)
{
    v = htonl(v);
    memcpy(p, &v, sizeof v);
}

static uint16_t get16(const uint8_t *p)
{
    uint16_t v;
    memcpy(&v, p, sizeof v);
    return ntohs(v);
}

static uint32_t get32(const uint8_t *p)
{
    uint32_t v;
    memcpy(&v, p, sizeof v);
    return ntohl(v);
}

static size_t packet_size(uint16_t len)
{
    /* Four-byte header plus value rounded up to a multiple of four. */
    return 4 + ((len + 3) / 4) * 4;
}

/* ---------- Protocol messages ---------- */

static void send_ack(uint32_t seq)
{
    uint8_t packet[8] = {0};

    put16(packet, ACK);
    put16(packet + 2, 4);
    put32(packet + 4, seq);

    Send(fd, packet, sizeof packet);
}

static void send_error(enum error_code code, uint16_t type,
                       uint16_t len, uint32_t seq)
{
    uint8_t packet[12] = {0};

    put16(packet, ERROR);
    put16(packet + 2, code == INVALID_TYPE ? 6 : 8);
    put32(packet + 4, (uint32_t)code);

    if (code == INVALID_MOVE)
        put32(packet + 8, seq);
    else
    {
        put16(packet + 8, type);
        if (code == INVALID_LENGTH)
            put16(packet + 10, len);
    }

    Send(fd, packet, sizeof packet);
}

static void send_heartbeat(void)
{
    uint8_t packet[8] = {0};

    put16(packet, HEARTBEAT);
    put16(packet + 2, 4);
    put32(packet + 4, heartbeat_id);

    Send(fd, packet, sizeof packet);
}

/* ---------- Game state ---------- */

static int finished(void)
{
    return winner() != 0 || next_seq == MAX_MOVES;
}

static void finish_or_wait(enum state next)
{
    if (finished())
    {
        state = GAME_OVER;
        printf("Game over. Winner: %d (0 = draw). q to quit.\n", winner());
    }
    else
    {
        state = next;
        puts(next == MY_TURN ? "Your turn (0-6):" : "Waiting for opponent...");
    }
}

/* ---------- Timer callbacks ---------- */

static void on_timeout(void *arg)
{
    (void)arg;

    if (state != WAIT_ACK)
        return;
    if (retries == MAX_RETRIES)
        fatal("No ACK: aborting game.");

    retries++;
    puts("ACK timeout: retransmitting MOVE");
    Send(fd, pending_move, sizeof pending_move);
    ack_timeout += ack_timeout;
    start_timer(ack_timer, ack_timeout);
}

static void on_heartbeat(void *arg)
{
    (void)arg;

    if (heartbeat_pending) // Wenn bereits ein Heartbeat gesendet wurde, aber keine Antwort kam
    {
        missed_heartbeats++;
        puts("Heartbeats...");
        if (missed_heartbeats >= MAX_MISSED_HEARTBEATS)
        {
            if (state == GAME_OVER)
                exit(EXIT_SUCCESS);
            fatal("Heartbeat timeout: opponent no longer responding.");
        }
    }
    else // Wenn noch kein Heartbeat gesendet wurde, den Heartbeat einleiten und die ID erhöhen
    {
        heartbeat_id++;
        heartbeat_pending = 1;
    }

    /* Repeat the same token until its response arrives. */
    send_heartbeat();
    start_timer(heartbeat_timer, HEARTBEAT_INTERVAL);
}

/* ---------- User input ---------- */

static void on_input(void *arg)
{
    (void)arg;
    char ch;
    ssize_t n = Read(STDIN_FILENO, &ch, 1);

    // Wandelt imput in zahlen um
    if (n == 0 || ch == 'q')
        exit(EXIT_SUCCESS);
    if (ch < '0' || ch > '6') {
        return;
    }

    int col = ch - '0';
    if (state != MY_TURN || !valid_move(col))
    {
        puts("Move not allowed");
        return;
    }

    pending_seq = next_seq++; // inkrementiert die Sequenznummer für den nächsten Zug
    memset(pending_move, 0, sizeof pending_move);
    put16(pending_move, MOVE);
    put16(pending_move + 2, 5);
    put32(pending_move + 4, pending_seq);
    pending_move[8] = (uint8_t)col;

    make_move(col, player);
    print_board();

    state = WAIT_ACK;
    retries = 0;
    ack_timeout = ACK_TIMEOUT;

    Send(fd, pending_move, sizeof pending_move);
    start_timer(ack_timer, ack_timeout);
}

/* ---------- Incoming messages ---------- */

static void handle_ack(uint32_t seq)
{
    if (state == WAIT_ACK && seq == pending_seq)
    {
        stop_timer(ack_timer);
        finish_or_wait(WAIT_MOVE);
    }
}

static void handle_move(uint32_t seq, uint8_t col)
{
    /* Previously accepted remote moves are acknowledged again. */
    if (seq < next_seq && seq <= MAX_MOVES)
    {
        send_ack(seq);
        return;
    }

    if ((state != WAIT_MOVE && state != WAIT_ACK) || seq != next_seq ||seq > MAX_MOVES || finished() || !valid_move(col))
    {
        send_error(INVALID_MOVE, 0, 0, seq);
        printf("%d", col);
        puts("Invalid remote MOVE");
        return;
    }

    /* A valid following MOVE implicitly confirms our pending MOVE. */
    if (state == WAIT_ACK)
        stop_timer(ack_timer);

    make_move(col, -player);
    remote_columns[seq] = (uint8_t)(col + 1);
    next_seq++;

    send_ack(seq);
    print_board();
    finish_or_wait(MY_TURN);
}

static void handle_heartbeat_response(const uint8_t *packet, uint16_t len)
{
    if (len == 4 && heartbeat_pending && get32(packet + 4) == heartbeat_id)
    {
        heartbeat_pending = 0;
        missed_heartbeats = 0;
    }
}

static void handle_error(const uint8_t *packet, uint16_t len)
{
    if (len != 6 && len != 8)
        return;

    uint32_t code = get32(packet + 4);

    if (code == INVALID_TYPE && len == 6)
        fprintf(stderr, "Peer rejected type %u\n", (unsigned)get16(packet + 8));
    else if (code == INVALID_LENGTH && len == 8)
        fprintf(stderr, "Peer rejected type %u, length %u\n",
                (unsigned)get16(packet + 8), (unsigned)get16(packet + 10));
    else if (code == INVALID_MOVE && len == 8)
    {
        uint32_t seq = get32(packet + 8);
        fprintf(stderr, "Peer rejected MOVE %lu\n", (unsigned long)seq);

        /* Local and remote boards may diverge; do not continue blindly. */
        if (state == WAIT_ACK && seq == pending_seq)
            fatal("Pending move rejected: aborting game.");
    }
}

static void on_receive(void *arg)
{
    (void)arg;
    uint8_t packet[65536];
    ssize_t n = Recv(fd, packet, sizeof packet);

    if (n < 4)
        return; /* No complete header available (also covers recv errors). */

    uint16_t type = get16(packet);
    uint16_t len = get16(packet + 2);

    if (type > ERROR)
    {
        send_error(INVALID_TYPE, type, 0, 0);
        return;
    }

    if ((size_t)n != packet_size(len) ||
        (type == MOVE && len != 5) || (type == ACK && len != 4) ||
        (type == ERROR && len != 6 && len != 8))
    {
        /* Do not answer malformed ERROR packets with another ERROR. */
        if (type != ERROR)
            send_error(INVALID_LENGTH, type, len, 0);
        return;
    }

    switch (type)
    {
        case MOVE:
            handle_move(get32(packet + 4), packet[8]);
            break;
        case ACK:
            handle_ack(get32(packet + 4));
            break;
        case HEARTBEAT:
            put16(packet, HEARTBEAT_RESPONSE);
            memset(packet + 4 + len, 0, (size_t)n - 4 - len);
            Send(fd, packet, (size_t)n);
            break;
        case HEARTBEAT_RESPONSE:
            handle_heartbeat_response(packet, len);
            break;
        case ERROR:
            handle_error(packet, len);
            break;
    }
}

/* ---------- Program startup ---------- */

int main(int argc, char **argv)
{
    if (argc != 5 || (strcmp(argv[4], "1") && strcmp(argv[4], "2")))
    {
        fprintf(stderr, "Usage: %s local_port peer_ipv4 peer_port player(1|2)\n", argv[0]);
        return EXIT_FAILURE;
    }

    player = strcmp(argv[4], "1") == 0 ? PLAYER_1 : PLAYER_2;
    state = player == PLAYER_1 ? MY_TURN : WAIT_MOVE;

    init_4clib();
    init_cblib();
    setup_socket(argv[1], argv[2], argv[3]);

    ack_timer = create_timer(on_timeout, NULL, "ACK");
    heartbeat_timer = create_timer(on_heartbeat, NULL, "Heartbeat");
    if (!ack_timer || !heartbeat_timer)
        fatal("Could not create timers");

    register_fd_callback(fd, on_receive, NULL);
    register_stdin_callback(on_input, NULL);
    start_timer(heartbeat_timer, HEARTBEAT_INTERVAL);

    print_board();
    puts(state == MY_TURN ? "Your turn (0-6):" : "Waiting for opponent...");
    handle_events();
    return 0;
}

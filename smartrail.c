/* SmartRail DSA engine. Reads one command per line on stdin, writes one JSON line per command. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>
#ifdef _WIN32
#include <windows.h>
#endif
/* On allocation failure, report it and stop; serve.py starts a fresh engine. */
static void *grow(void *p, size_t n) {
    p = realloc(p, n ? n : 1);
    if (!p) { puts("{\"error\":\"Out of memory\"}"); exit(1); }
    return p;
}

/* ---------- FIFO queue (linked list): enqueue and dequeue are O(1) ---------- */
typedef struct Node { int value; struct Node *next; } Node;
typedef struct { Node *head, *tail; } Queue;
static void enqueue(Queue *q, int v) {
    Node *n = grow(NULL, sizeof *n); n->value = v; n->next = NULL;
    if (q->tail) q->tail->next = n; else q->head = n;
    q->tail = n;
}
static int dequeue(Queue *q) { /* caller checks q->head first */
    Node *n = q->head; int v = n->value;
    q->head = n->next; if (!q->head) q->tail = NULL;
    free(n); return v;
}
static void clearQueue(Queue *q) { while (q->head) dequeue(q); }

/* ---------- Graph: weighted, undirected adjacency lists ---------- */
typedef struct Edge { int to; double w; struct Edge *next; } Edge;
typedef struct { Edge **adj; int n, cap, edges; } Graph;
/* Capacity doubles when full, so adding V vertices reallocates only O(log V) times. */
static void addVertex(Graph *g) {
    if (g->n == g->cap) { g->cap = g->cap ? g->cap * 2 : 16; g->adj = grow(g->adj, g->cap * sizeof *g->adj); }
    g->adj[g->n++] = NULL;
}
static void link_(Graph *g, int a, int b, double w) {
    Edge *e = grow(NULL, sizeof *e); e->to = b; e->w = w; e->next = g->adj[a]; g->adj[a] = e;
}
static int addEdge(Graph *g, int a, int b, double w) {
    if (a < 0 || b < 0 || a >= g->n || b >= g->n || !isfinite(w) || w < 0) return 0;
    link_(g, a, b, w); link_(g, b, a, w); g->edges++; return 1;
}
static void freeGraph(Graph *g) {
    for (int i = 0; i < g->n; i++) while (g->adj[i]) { Edge *e = g->adj[i]; g->adj[i] = e->next; free(e); }
    free(g->adj); memset(g, 0, sizeof *g);
}

/* ---------- Binary min-heap: push and pop are O(log n) ---------- */
typedef struct { double d; int v; } Item;
typedef struct { Item *a; int n, cap; } Heap;
static void push(Heap *h, double d, int v) {
    if (h->n == h->cap) { h->cap = h->cap * 2 + 16; h->a = grow(h->a, h->cap * sizeof *h->a); }
    int i = h->n++;
    while (i && h->a[(i - 1) / 2].d > d) { h->a[i] = h->a[(i - 1) / 2]; i = (i - 1) / 2; }
    h->a[i].d = d; h->a[i].v = v;
}
static Item pop(Heap *h) {
    Item top = h->a[0], last = h->a[--h->n]; int i = 0, c;
    while ((c = 2 * i + 1) < h->n) {
        if (c + 1 < h->n && h->a[c + 1].d < h->a[c].d) c++;
        if (h->a[c].d >= last.d) break;
        h->a[i] = h->a[c]; i = c;
    }
    if (h->n) h->a[i] = last;
    return top;
}

/* ---------- Dijkstra, O((V + E) log V). Returns distance, or -1 if unreachable ---------- */
static double dijkstra(const Graph *g, int s, int t, int *prev, double *dist) {
    Heap h = {0};
    for (int i = 0; i < g->n; i++) { dist[i] = -1; prev[i] = -1; }
    dist[s] = 0; push(&h, 0, s);
    while (h.n) {
        Item it = pop(&h);
        if (it.v == t) break;
        if (it.d > dist[it.v]) continue; /* outdated heap entry */
        for (Edge *e = g->adj[it.v]; e; e = e->next) {
            double d = it.d + e->w;
            if (dist[e->to] < 0 || d < dist[e->to]) { dist[e->to] = d; prev[e->to] = it.v; push(&h, d, e->to); }
        }
    }
    free(h.a); return dist[t];
}

/* ---------- BFS with the queue above, O(V + E) ---------- */
static int bfs(const Graph *g, int s, char *seen, int *order) {
    Queue q = {0}; int count = 0;
    seen[s] = 1; enqueue(&q, s);
    while (q.head) {
        int u = dequeue(&q); order[count++] = u;
        for (Edge *e = g->adj[u]; e; e = e->next) if (!seen[e->to]) { seen[e->to] = 1; enqueue(&q, e->to); }
    }
    return count;
}
static void printList(const int *a, int n) { putchar('['); for (int i = 0; i < n; i++) printf("%s%d", i ? "," : "", a[i]); putchar(']'); }
static void fail(const char *m) { printf("{\"error\":\"%s\"}\n", m); }

/* BFS from every unvisited vertex finds each connected component; report the largest. */
static void components(const Graph *g) {
    char *seen = grow(NULL, g->n); int *order = grow(NULL, g->n * sizeof *order), *best = grow(NULL, g->n * sizeof *best);
    int bestN = 0, parts = 0; memset(seen, 0, g->n);
    for (int s = 0; s < g->n; s++) if (!seen[s]) {
        int c = bfs(g, s, seen, order); parts++;
        if (c > bestN) { bestN = c; memcpy(best, order, c * sizeof *order); }
    }
    printf("{\"components\":%d,\"largest\":", parts); printList(best, bestN); puts("}");
    free(seen); free(order); free(best);
}

/* ---------- Booking system ---------- */
#define SEATS 5
static const char *STOPS[] = {"MYS MYA RMGM SBC", "SBC RMGM MYA MYS", "SBC HAS MAQ", "MYS HAS ASK RRB UBL", "SBC ASK RRB SMET"};
typedef struct { char pnr[12], date[11], from[8], to[8], phone[11], name[244], status[10]; int train, count, demo; double promoted; } Booking;
static Booking *B; static int nB; static const char *file;

static int sameRun(const Booking *b, int train, const char *date, const char *status) {
    return b->train == train && !strcmp(b->date, date) && !strcmp(b->status, status);
}
static int freeSeats(int train, const char *date) {
    int left = SEATS;
    for (int i = 0; i < nB; i++) if (sameRun(&B[i], train, date, "CONFIRMED")) left -= B[i].count;
    return left;
}
/* Array order is arrival order, so enqueuing in that order keeps the list FIFO. */
static Queue waitingList(int train, const char *date) {
    Queue q = {0};
    for (int i = 0; i < nB; i++) if (sameRun(&B[i], train, date, "WAITING")) enqueue(&q, i);
    return q;
}
static int position(int i) {
    if (strcmp(B[i].status, "WAITING")) return 0;
    Queue q = waitingList(B[i].train, B[i].date); int p = 1;
    while (q.head && dequeue(&q) != i) p++;
    clearQueue(&q); return p;
}
/* Strict FIFO: stop as soon as the front group does not fit. */
static void promote(int train, const char *date) {
    Queue q = waitingList(train, date); int left = freeSeats(train, date);
    while (q.head && B[q.head->value].count <= left) {
        Booking *b = &B[dequeue(&q)];
        strcpy(b->status, "CONFIRMED"); b->promoted = (double)time(NULL) * 1000; left -= b->count;
    }
    clearQueue(&q);
}
static void writeBooking(FILE *f, const Booking *b, int pos) {
    fprintf(f, "{\"pnr\":\"%s\",\"train\":%d,\"date\":\"%s\",\"from\":\"%s\",\"to\":\"%s\",\"count\":%d,\"phone\":\"%s\",\"status\":\"%s\",\"promotedAt\":%.0f,\"demo\":%d,\"name\":\"%s\"",
            b->pnr, b->train, b->date, b->from, b->to, b->count, b->phone, b->status, b->promoted, b->demo, b->name);
    if (pos >= 0) fprintf(f, ",\"position\":%d", pos);
    fputc('}', f);
}
/* Write a temporary file first so a crash cannot leave half a database. */
static int save(void) {
    char tmp[300]; snprintf(tmp, sizeof tmp, "%s.tmp", file);
    FILE *f = fopen(tmp, "w"); if (!f) return 0;
    fputs("[\n", f);
    for (int i = 0; i < nB; i++) { writeBooking(f, &B[i], -1); fputs(i + 1 < nB ? ",\n" : "\n", f); }
    fputs("]\n", f);
    int ok = !ferror(f); if (fclose(f)) ok = 0;
    if (!ok) return 0;
#ifdef _WIN32
    return MoveFileExA(tmp, file, MOVEFILE_REPLACE_EXISTING) != 0;
#else
    return !rename(tmp, file);
#endif
}
static Booking *append(void) { B = grow(B, (nB + 1) * sizeof *B); memset(&B[nB], 0, sizeof *B); return &B[nB++]; }
static int serves(int train, const char *from, const char *to) {
    char s[64], *t; int i = 0, a = -1, z = -1;
    strcpy(s, STOPS[train]);
    for (t = strtok(s, " "); t; t = strtok(NULL, " "), i++) { if (!strcmp(t, from)) a = i; if (!strcmp(t, to)) z = i; }
    return a >= 0 && z > a;
}
/* A real calendar date in YYYY-MM-DD form, including leap years. */
static int validDate(const char *s) {
    int y, m, d, used = 0, days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (strlen(s) != 10 || s[4] != '-' || s[7] != '-' || strspn(s, "0123456789-") != 10) return 0;
    if (sscanf(s, "%4d-%2d-%2d%n", &y, &m, &d, &used) != 3 || used != 10) return 0;
    if (y % 4 == 0 && (y % 100 || y % 400 == 0)) days[1] = 29;
    return m >= 1 && m <= 12 && d >= 1 && d <= days[m - 1];
}
static int validPhone(const char *s) { return strlen(s) == 10 && strspn(s, "0123456789") == 10; }
static int validName(const char *s) {
    int visible = 0;
    if (strlen(s) > 240) return 0;
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c < 32 || c == 127 || c == '"' || c == '\\') return 0;
        if (c != ' ') visible = 1;
    }
    return visible;
}
static void load(void) {
    FILE *f = fopen(file, "r"); char line[1024];
    if (!f) return;
    while (fgets(line, sizeof line, f)) {
        if (line[0] != '{') continue;
        Booking *b = append();
        if (sscanf(line, "{\"pnr\":\"%11[^\"]\",\"train\":%d,\"date\":\"%10[^\"]\",\"from\":\"%7[^\"]\",\"to\":\"%7[^\"]\",\"count\":%d,\"phone\":\"%10[^\"]\",\"status\":\"%9[^\"]\",\"promotedAt\":%lf,\"demo\":%d,\"name\":\"%243[^\"]\"",
                   b->pnr, &b->train, b->date, b->from, b->to, &b->count, b->phone, b->status, &b->promoted, &b->demo, b->name) != 11) {
            fprintf(stderr, "bookings.json is damaged; not overwriting it\n"); exit(1); }
        if (b->train < 0 || b->train > 4 || b->count < 1 || b->count > 4 || !validDate(b->date) || !serves(b->train, b->from, b->to) ||
            (strcmp(b->status, "CONFIRMED") && strcmp(b->status, "WAITING") && strcmp(b->status, "CANCELLED"))) {
            fprintf(stderr, "bookings.json has an invalid record; not overwriting it\n"); exit(1); }
    }
    fclose(f);
}
static void today(char *out, int plusDays) { time_t t = time(NULL) + plusDays * 86400; strftime(out, 11, "%Y-%m-%d", localtime(&t)); }
/* Confirm if seats are free and nobody is already waiting; otherwise join the queue. */
static Booking *book(int train, const char *date, const char *from, const char *to, int count, const char *phone, const char *name, int demo) {
    Queue q = waitingList(train, date);
    const char *status = !q.head && count <= freeSeats(train, date) ? "CONFIRMED" : "WAITING";
    clearQueue(&q);
    char pnr[12]; int used;
    do { snprintf(pnr, sizeof pnr, "SR%04d%04d", (unsigned)rand() % 10000u, (unsigned)rand() % 10000u); used = 0;
         for (int i = 0; i < nB; i++) if (!strcmp(B[i].pnr, pnr)) used = 1; } while (used);
    Booking *b = append();
    strcpy(b->pnr, pnr); strcpy(b->status, status); strcpy(b->date, date); strcpy(b->from, from); strcpy(b->to, to);
    strcpy(b->phone, phone); snprintf(b->name, sizeof b->name, "%s", name); b->train = train; b->count = count; b->demo = demo;
    return b;
}
static void state(void) {
    printf("{\"bookings\":[");
    for (int i = 0; i < nB; i++) { if (i) putchar(','); writeBooking(stdout, &B[i], position(i)); }
    printf("],\"runs\":[");
    for (int i = 0, first = 1; i < nB; i++) {
        int j = 0; while (j < i && !(B[j].train == B[i].train && !strcmp(B[j].date, B[i].date))) j++;
        if (j < i) continue;
        printf("%s{\"train\":%d,\"date\":\"%s\",\"free\":%d,\"waiting\":", first ? "" : ",", B[i].train, B[i].date, freeSeats(B[i].train, B[i].date));
        Queue q = waitingList(B[i].train, B[i].date); int w = 0; while (q.head) { dequeue(&q); w++; }
        printf("%d}", w); first = 0;
    }
    puts("]}");
}
/* If saving fails, stop so memory never disagrees with the file. */
static void commit(const char *reply) { if (save()) puts(reply); else { fail("Could not save bookings"); exit(1); } }

int main(int argc, char **argv) {
    static Graph G[2]; char line[1024], reply[64];
    file = argc > 1 ? argv[1] : "data/bookings.json";
    srand((unsigned)time(NULL)); load();
    while (fgets(line, sizeof line, stdin)) {
        int k, a, b, n, m, train, count; double w;
        char date[11], from[8], to[8], phone[11], name[244], pnr[12];
        if (!strchr(line, '\n') && !feof(stdin)) { int c; while ((c = getchar()) != '\n' && c != EOF) {} fail("Command too long"); fflush(stdout); continue; }
        line[strcspn(line, "\r\n")] = 0;
        if (sscanf(line, "GRAPH %d %d %d", &k, &n, &m) == 3 && (k == 0 || k == 1)) {
            int ok = n >= 1 && n <= 2000000 && m >= 0;
            freeGraph(&G[k]);
            for (int i = 0; ok && i < n; i++) addVertex(&G[k]);
            for (int i = 0; i < m; i++) /* always consume all m lines */
                if (!fgets(line, sizeof line, stdin) || sscanf(line, "%d %d %lf", &a, &b, &w) != 3 || !addEdge(&G[k], a, b, w)) ok = 0;
            if (ok) components(&G[k]); else { freeGraph(&G[k]); fail("Invalid graph"); }
        } else if (sscanf(line, "ROUTE %d %d %d", &k, &a, &b) == 3 && (k == 0 || k == 1)) {
            if (a < 0 || b < 0 || a >= G[k].n || b >= G[k].n) { fail("Unknown station or empty graph"); }
            else {
                int *prev = grow(NULL, G[k].n * sizeof *prev), *path = grow(NULL, G[k].n * sizeof *path), len = 0;
                double *dist = grow(NULL, G[k].n * sizeof *dist);
                double d = dijkstra(&G[k], a, b, prev, dist);
                if (d < 0) fail("No connected track between these stations");
                else {
                    for (int v = b; v != -1; v = prev[v]) path[len++] = v;
                    for (int i = 0; i < len / 2; i++) { int t = path[i]; path[i] = path[len - 1 - i]; path[len - 1 - i] = t; }
                    printf("{\"distance\":%.3f,\"path\":", d); printList(path, len);
                    printf(",\"cumulative\":["); /* distance from the start to each path vertex */
                    for (int i = 0; i < len; i++) printf("%s%.3f", i ? "," : "", dist[path[i]]);
                    puts("]}");
                }
                free(prev); free(path); free(dist);
            }
        } else if (sscanf(line, "BFS %d %d", &k, &a) == 2 && (k == 0 || k == 1)) {
            if (a < 0 || a >= G[k].n) fail("Unknown station or empty graph");
            else {
                char *seen = grow(NULL, G[k].n); int *order = grow(NULL, G[k].n * sizeof *order); memset(seen, 0, G[k].n);
                int c = bfs(&G[k], a, seen, order); printf("{\"order\":"); printList(order, c); puts("}");
                free(seen); free(order);
            }
        } else if (sscanf(line, "BOOK %d %10s %7s %7s %d %10s %243[^\n]", &train, date, from, to, &count, phone, name) == 7) {
            char now[11]; today(now, 0);
            if (train < 0 || train > 4 || !serves(train, from, to)) fail("Train does not serve this trip");
            else if (count < 1 || count > 4) fail("Passengers must be 1 to 4");
            else if (!validDate(date)) fail("That is not a real calendar date");
            else if (!validPhone(phone)) fail("Mobile number must be 10 digits");
            else if (!validName(name)) fail("Invalid passenger name");
            else if (strcmp(date, now) < 0) fail("Choose today or a later date");
            else { snprintf(reply, sizeof reply, "{\"pnr\":\"%s\"}", book(train, date, from, to, count, phone, name, 0)->pnr); commit(reply); }
        } else if (sscanf(line, "CANCEL %11s", pnr) == 1) {
            int i = 0; while (i < nB && strcmp(B[i].pnr, pnr)) i++;
            if (i == nB || !strcmp(B[i].status, "CANCELLED")) fail("No active booking with that PNR");
            else { strcpy(B[i].status, "CANCELLED"); promote(B[i].train, B[i].date); commit("{\"ok\":true}"); }
        } else if (!strcmp(line, "DEMO add")) {
            int have = 0; for (int i = 0; i < nB; i++) have |= B[i].demo;
            const char *who[] = {"Demo Asha", "Demo Ravi", "Demo Meena", "Demo Kiran"}; int size[] = {3, 2, 2, 1};
            today(date, 1);
            for (int i = 0; !have && i < 4; i++) book(0, date, "MYS", "SBC", size[i], "0000000000", who[i], 1);
            commit("{\"ok\":true}");
        } else if (!strcmp(line, "DEMO remove")) {
            int kept = 0; for (int i = 0; i < nB; i++) if (!B[i].demo) B[kept++] = B[i];
            nB = kept;
            for (int i = 0; i < nB; i++) promote(B[i].train, B[i].date);
            commit("{\"ok\":true}");
        } else if (!strncmp(line, "HEAP ", 5)) { /* heap self-test: pops numbers in ascending order */
            Heap h = {0}; int used = 0; char *p = line + 5;
            while (sscanf(p, "%lf%n", &w, &used) == 1) { push(&h, w, 0); p += used; }
            printf("{\"popped\":["); for (int i = 0; h.n; i++) printf("%s%g", i ? "," : "", pop(&h).d); puts("]}");
            free(h.a);
        } else if (sscanf(line, "STATS %d", &k) == 1 && (k == 0 || k == 1)) {
            printf("{\"vertices\":%d,\"capacity\":%d,\"edges\":%d}\n", G[k].n, G[k].cap, G[k].edges);
        } else if (!strncmp(line, "QUEUE ", 6)) { /* FIFO self-test */
            Queue q = {0}; int used = 0, first = 1; char *p = line + 6;
            while (sscanf(p, "%d%n", &a, &used) == 1) { enqueue(&q, a); p += used; }
            printf("{\"dequeued\":[");
            while (q.head) { printf("%s%d", first ? "" : ",", dequeue(&q)); first = 0; }
            puts("]}");
        } else if (!strcmp(line, "STATE")) state();
        else fail("Unknown command");
        fflush(stdout);
    }
    freeGraph(&G[0]); freeGraph(&G[1]); free(B); return 0;
}

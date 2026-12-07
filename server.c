#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "common.h"

#define MAX_CLIENTS 64
#define MAX_GAMES   32
#define MAX_STATS   256
#define FLEET_N     10
#define BOARD       10

static const int FLEET[FLEET_N] = {4, 3, 3, 2, 2, 2, 1, 1, 1, 1};

typedef struct {
	int used;
	pid_t pid;
	char login[NAME_MAX_LEN + 1];
	int wfd;
	int game;
	int dead;
} Client;

typedef struct {
	char login[NAME_MAX_LEN + 1];
	int wins;
	int losses;
} Stat;

typedef struct {
	int used;
	char name[NAME_MAX_LEN + 1];
	int player[2];
	int playing;
	int turn;
	unsigned char cell[2][BOARD * BOARD];
	unsigned char sid[2][BOARD * BOARD];
	int rem[2][FLEET_N + 1];
	int left[2];
} Game;

static Client clients[MAX_CLIENTS];
static Game games[MAX_GAMES];
static Stat stats[MAX_STATS];
static int stats_n = 0;

static const char *stats_path = "battleship_stats.txt";
static const char *server_path = SERVER_FIFO_DEFAULT;
static volatile sig_atomic_t stop_flag = 0;


static uint32_t rng_state = 2463534242u;

static uint32_t rng_next(void) {
	rng_state ^= rng_state << 13;
	rng_state ^= rng_state >> 17;
	rng_state ^= rng_state << 5;
	return rng_state;
}

static void rng_seed(void) {
	int fd = open("/dev/urandom", O_RDONLY);
	if (fd >= 0) {
		uint32_t s = 0;
		if (read(fd, &s, sizeof(s)) == (ssize_t)sizeof(s) && s != 0)
			rng_state = s;
		close(fd);
	}
}


static Stat *find_stat(const char *login, int create) {
	for (int i = 0; i < stats_n; ++i) {
		if (strcmp(stats[i].login, login) == 0)
			return &stats[i];
	}
	if (!create || stats_n >= MAX_STATS)
		return NULL;
	Stat *s = &stats[stats_n++];
	memset(s, 0, sizeof(*s));
	snprintf(s->login, sizeof(s->login), "%s", login);
	return s;
}

static void load_stats(void) {
	FILE *f = fopen(stats_path, "r");
	if (f == NULL)
		return;
	char login[NAME_MAX_LEN + 1];
	int w, l;
	while (fscanf(f, "%20s %d %d", login, &w, &l) == 3) {
		Stat *s = find_stat(login, 1);
		if (s != NULL) {
			s->wins = w;
			s->losses = l;
		}
	}
	fclose(f);
}

static void save_stats(void) {
	char tmp[256];
	snprintf(tmp, sizeof(tmp), "%s.tmp", stats_path);
	FILE *f = fopen(tmp, "w");
	if (f == NULL) {
		fprintf(stderr, "[server] warning: cannot write statistics file\n");
		return;
	}
	for (int i = 0; i < stats_n; ++i)
		fprintf(f, "%s %d %d\n", stats[i].login, stats[i].wins, stats[i].losses);
	fclose(f);
	if (rename(tmp, stats_path) == -1)
		fprintf(stderr, "[server] warning: cannot rename statistics file\n");
}


static void send_to(int ci, const char *fmt, ...) {
	Client *c = &clients[ci];
	if (!c->used || c->dead)
		return;
	char buf[MSG_MAX];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	if (n <= 0)
		return;
	if (n >= (int)sizeof(buf))
		n = sizeof(buf) - 1;
	if (write(c->wfd, buf, (size_t)n) != n)
		c->dead = 1;
}

static void reply_direct(pid_t pid, const char *msg) {
	char path[128];
	snprintf(path, sizeof(path), CLIENT_FIFO_FMT, (int)pid);
	int fd = open(path, O_WRONLY | O_NONBLOCK);
	if (fd < 0)
		return;
	ssize_t w = write(fd, msg, strlen(msg));
	(void)w;
	close(fd);
}


static void clear_board(Game *g, int p) {
	memset(g->cell[p], 0, sizeof(g->cell[p]));
	memset(g->sid[p], 0, sizeof(g->sid[p]));
	memset(g->rem[p], 0, sizeof(g->rem[p]));
	g->left[p] = 0;
}

static int can_place(const Game *g, int p, int r, int c, int len, int vertical) {
	for (int i = 0; i < len; ++i) {
		int rr = r + (vertical ? i : 0);
		int cc = c + (vertical ? 0 : i);
		if (rr < 0 || rr >= BOARD || cc < 0 || cc >= BOARD)
			return 0;
		for (int dr = -1; dr <= 1; ++dr) {
			for (int dc = -1; dc <= 1; ++dc) {
				int nr = rr + dr, nc = cc + dc;
				if (nr < 0 || nr >= BOARD || nc < 0 || nc >= BOARD)
					continue;
				if (g->sid[p][nr * BOARD + nc] != 0)
					return 0;
			}
		}
	}
	return 1;
}

static void place_fleet(Game *g, int p) {
	for (;;) {
		clear_board(g, p);
		int ok = 1;
		for (int s = 0; s < FLEET_N && ok; ++s) {
			int len = FLEET[s];
			int placed = 0;
			for (int t = 0; t < 500 && !placed; ++t) {
				int vertical = (int)(rng_next() & 1u);
				int r = (int)(rng_next() % BOARD);
				int c = (int)(rng_next() % BOARD);
				if (!can_place(g, p, r, c, len, vertical))
					continue;
				for (int i = 0; i < len; ++i) {
					int rr = r + (vertical ? i : 0);
					int cc = c + (vertical ? 0 : i);
					g->cell[p][rr * BOARD + cc] = 1;
					g->sid[p][rr * BOARD + cc] = (unsigned char)(s + 1);
				}
				g->rem[p][s + 1] = len;
				g->left[p] += len;
				placed = 1;
			}
			if (!placed)
				ok = 0;
		}
		if (ok)
			return;
	}
}

static int render_boards(char *out, size_t cap, const Game *g, int me) {
	int en = 1 - me;
	int n = 0;
	n += snprintf(out + n, cap - n, "\n   Ваше поле                    Поле соперника\n");
	n += snprintf(out + n, cap - n, "   A B C D E F G H I J       A B C D E F G H I J\n");
	for (int r = 0; r < BOARD; ++r) {
		n += snprintf(out + n, cap - n, "%2d ", r + 1);
		for (int c = 0; c < BOARD; ++c) {
			unsigned char v = g->cell[me][r * BOARD + c];
			char ch = v == 0 ? '.' : v == 1 ? 'S' : v == 2 ? 'o' : 'X';
			n += snprintf(out + n, cap - n, "%c ", ch);
		}
		n += snprintf(out + n, cap - n, "   %2d ", r + 1);
		for (int c = 0; c < BOARD; ++c) {
			unsigned char v = g->cell[en][r * BOARD + c];
			char ch = v == 2 ? 'o' : v == 3 ? 'X' : '.';
			n += snprintf(out + n, cap - n, "%c ", ch);
		}
		n += snprintf(out + n, cap - n, "\n");
	}
	n += snprintf(out + n, cap - n, "S - ваш корабль, X - попадание, o - промах\n");
	return n;
}

static void send_boards(const Game *g, int p) {
	char buf[MSG_MAX];
	render_boards(buf, sizeof(buf), g, p);
	send_to(g->player[p], "%s", buf);
}

static int find_client(pid_t pid) {
	for (int i = 0; i < MAX_CLIENTS; ++i) {
		if (clients[i].used && clients[i].pid == pid)
			return i;
	}
	return -1;
}

static int find_game(const char *name) {
	for (int i = 0; i < MAX_GAMES; ++i) {
		if (games[i].used && strcmp(games[i].name, name) == 0)
			return i;
	}
	return -1;
}

static void end_game(int gi, int winner, const char *reason) {
	Game *g = &games[gi];
	int loser = 1 - winner;
	int wc = g->player[winner];
	int lc = g->player[loser];
	Stat *ws = find_stat(clients[wc].login, 1);
	Stat *ls = find_stat(clients[lc].login, 1);
	if (ws) ws->wins++;
	if (ls) ls->losses++;
	save_stats();
	printf("[server] game '%s' finished: winner %s, loser %s (%s)\n", g->name, clients[wc].login, clients[lc].login, reason);
	fflush(stdout);
	send_to(wc, "\n*** ПОБЕДА! %s ***\nВы вернулись в лобби (list, create, join, stats).\n", reason);
	send_to(lc, "\n*** ПОРАЖЕНИЕ. %s ***\nВы вернулись в лобби (list, create, join, stats).\n", reason);
	clients[wc].game = -1;
	clients[lc].game = -1;
	g->used = 0;
}

static void start_game(int gi) {
	Game *g = &games[gi];
	place_fleet(g, 0);
	place_fleet(g, 1);
	g->playing = 1;
	g->turn = (int)(rng_next() & 1u);
	for (int p = 0; p < 2; ++p) {
		send_to(g->player[p], "\n=== Игра '%s' началась! Ваш соперник: %s ===\n",
		        g->name, clients[g->player[1 - p]].login);
		send_boards(g, p);
		send_to(g->player[p], g->turn == p ? "Ваш ход. Введите, например: B5\n"
		                                   : "Ход соперника. Ждите...\n");
	}
	printf("[server] game '%s' started: %s vs %s\n", g->name,
	       clients[g->player[0]].login, clients[g->player[1]].login);
	fflush(stdout);
}

static void drop_client(int ci, const char *why) {
	Client *c = &clients[ci];
	printf("[server] client %s (pid %d) left: %s\n", c->login, (int)c->pid, why);
	fflush(stdout);
	c->dead = 1;
	if (c->game >= 0) {
		Game *g = &games[c->game];
		int me = (g->player[0] == ci) ? 0 : 1;
		if (!g->playing) {
			g->used = 0;
		} else {
			end_game(c->game, 1 - me, "соперник вышел из игры или отключился");
		}
	}
	close(c->wfd);
	char path[128];
	snprintf(path, sizeof(path), CLIENT_FIFO_FMT, (int)c->pid);
	unlink(path);
	memset(c, 0, sizeof(*c));
	c->game = -1;
}

static void reap_dead(void) {
	int again = 1;
	while (again) {
		again = 0;
		for (int i = 0; i < MAX_CLIENTS; ++i) {
			if (clients[i].used && clients[i].dead) {
				drop_client(i, "connection lost");
				again = 1;
			}
		}
	}
}

static void check_alive(void) {
	for (int i = 0; i < MAX_CLIENTS; ++i) {
		if (clients[i].used && !clients[i].dead) {
			if (kill(clients[i].pid, 0) == -1 && errno == ESRCH)
				clients[i].dead = 1;
		}
	}
	reap_dead();
}


static void handle_hello(pid_t pid, const char *login) {
	if (find_client(pid) >= 0)
		return;
	if (!valid_name(login)) {
		reply_direct(pid, "Ошибка: логин может содержать только буквы, цифры, _ и - (до 20 символов).\n!QUIT\n");
		return;
	}
	for (int i = 0; i < MAX_CLIENTS; ++i) {
		if (clients[i].used && strcmp(clients[i].login, login) == 0) {
			reply_direct(pid, "Ошибка: игрок с таким логином уже в сети.\n!QUIT\n");
			return;
		}
	}
	int slot = -1;
	for (int i = 0; i < MAX_CLIENTS; ++i) {
		if (!clients[i].used) { slot = i; break; }
	}
	if (slot < 0) {
		reply_direct(pid, "Ошибка: на сервере нет свободных мест.\n!QUIT\n");
		return;
	}
	char path[128];
	snprintf(path, sizeof(path), CLIENT_FIFO_FMT, (int)pid);
	int wfd = open(path, O_WRONLY | O_NONBLOCK);
	if (wfd < 0)
		return;
	Client *c = &clients[slot];
	memset(c, 0, sizeof(*c));
	c->used = 1;
	c->pid = pid;
	c->wfd = wfd;
	c->game = -1;
	snprintf(c->login, sizeof(c->login), "%s", login);
	Stat *s = find_stat(login, 1);
	send_to(slot, "Добро пожаловать, %s! Ваша статистика: побед %d, поражений %d.\n",
	        login, s ? s->wins : 0, s ? s->losses : 0);
	printf("[server] client %s connected (pid %d)\n", login, (int)pid);
	fflush(stdout);
}

static void handle_create(int ci, const char *name) {
	Client *c = &clients[ci];
	if (c->game >= 0) { send_to(ci, "Вы уже в игре.\n"); return; }
	if (!valid_name(name)) { send_to(ci, "Неверное имя игры (буквы, цифры, _ и -, до 20 символов).\n"); return; }
	if (find_game(name) >= 0) { send_to(ci, "Игра с таким именем уже существует.\n"); return; }
	int gi = -1;
	for (int i = 0; i < MAX_GAMES; ++i) {
		if (!games[i].used) { gi = i; break; }
	}
	if (gi < 0) { send_to(ci, "Достигнут предел числа игр на сервере.\n"); return; }
	Game *g = &games[gi];
	memset(g, 0, sizeof(*g));
	g->used = 1;
	snprintf(g->name, sizeof(g->name), "%s", name);
	g->player[0] = ci;
	g->player[1] = -1;
	c->game = gi;
	send_to(ci, "Игра '%s' создана. Ждём соперника (он должен ввести: join %s)...\n", name, name);
}

static void handle_join(int ci, const char *name) {
	Client *c = &clients[ci];
	if (c->game >= 0) { send_to(ci, "Вы уже в игре.\n"); return; }
	int gi = find_game(name);
	if (gi < 0) { send_to(ci, "Игры '%s' не существует.\n", name); return; }
	Game *g = &games[gi];
	if (g->playing) { send_to(ci, "В этой игре уже играют двое.\n"); return; }
	g->player[1] = ci;
	c->game = gi;
	start_game(gi);
}

static void handle_list(int ci) {
	char buf[MSG_MAX];
	int n = 0, count = 0;
	n += snprintf(buf + n, sizeof(buf) - n, "Игры на сервере:\n");
	for (int i = 0; i < MAX_GAMES; ++i) {
		Game *g = &games[i];
		if (!g->used)
			continue;
		++count;
		if (g->playing)
			n += snprintf(buf + n, sizeof(buf) - n, "  %-20s идет игра: %s vs %s\n", g->name,
			              clients[g->player[0]].login, clients[g->player[1]].login);
		else
			n += snprintf(buf + n, sizeof(buf) - n, "  %-20s ждет соперника (создал %s)\n", g->name,
			              clients[g->player[0]].login);
	}
	if (count == 0)
		n += snprintf(buf + n, sizeof(buf) - n, "  (пока нет ни одной игры, создайте: create <имя>)\n");
	send_to(ci, "%s", buf);
}

static void handle_stats(int ci) {
	Stat *s = find_stat(clients[ci].login, 1);
	int w = s ? s->wins : 0, l = s ? s->losses : 0;
	send_to(ci, "Статистика %s: побед %d, поражений %d, всего игр %d.\n", clients[ci].login, w, l, w + l);
}

static int parse_coord(const char *s, int *row, int *col) {
	if (s[0] == '\0')
		return 0;
	char letter = s[0];
	if (letter >= 'a' && letter <= 'j') letter = (char)(letter - 'a' + 'A');
	if (letter < 'A' || letter > 'J')
		return 0;

	int num = 0, digits = 0;
	for (const char *p = s + 1; *p != '\0'; ++p) {
		if (*p < '0' || *p > '9')
			return 0;
		num = num * 10 + (*p - '0');
		if (++digits > 2)
			return 0;
	}
	if (digits == 0 || num < 1 || num > BOARD)
		return 0;
	*col = letter - 'A';
	*row = num - 1;
	return 1;
}

static void mark_around_sunk(Game *g, int target, int id) {
	for (int r = 0; r < BOARD; ++r) {
		for (int c = 0; c < BOARD; ++c) {
			if (g->sid[target][r * BOARD + c] != id)
				continue;
			for (int dr = -1; dr <= 1; ++dr) {
				for (int dc = -1; dc <= 1; ++dc) {
					int nr = r + dr, nc = c + dc;
					if (nr < 0 || nr >= BOARD || nc < 0 || nc >= BOARD)
						continue;
					if (g->cell[target][nr * BOARD + nc] == 0)
						g->cell[target][nr * BOARD + nc] = 2;
				}
			}
		}
	}
}

static void handle_shot(int ci, const char *coord) {
	Client *c = &clients[ci];
	if (c->game < 0) { send_to(ci, "Вы не в игре.\n"); return; }
	int gi = c->game;
	Game *g = &games[gi];
	if (!g->playing) { send_to(ci, "Игра еще не началась: ждем соперника.\n"); return; }
	int me = (g->player[0] == ci) ? 0 : 1;
	int en = 1 - me;
	if (g->turn != me) { send_to(ci, "Сейчас ход соперника.\n"); return; }
	int r, col;
	if (!parse_coord(coord, &r, &col)) {
		send_to(ci, "Неверные координаты. Пример: B5 (буква A-J и число 1-10).\n");
		return;
	}
	int idx = r * BOARD + col;
	if (g->cell[en][idx] >= 2) {
		send_to(ci, "Вы уже стреляли в эту клетку. Выберите другую.\n");
		return;
	}
	char label[16];
	snprintf(label, sizeof(label), "%c%d", 'A' + col, r + 1);
	const char *result;
	int hit = 0, sunk = 0;
	if (g->cell[en][idx] == 0) {
		g->cell[en][idx] = 2;
		result = "МИМО";
	} else {
		g->cell[en][idx] = 3;
		hit = 1;
		int id = g->sid[en][idx];
		g->rem[en][id]--;
		g->left[en]--;
		if (g->rem[en][id] == 0) {
			sunk = 1;
			mark_around_sunk(g, en, id);
			result = "КОРАБЛЬ ПОТОПЛЕН!";
		} else {
			result = "ПОПАДАНИЕ!";
		}
	}
	if (g->left[en] == 0) {
		send_to(ci, "\nВы стреляете %s: %s\n", label, result);
		send_to(g->player[en], "\nСоперник стреляет %s: %s\n", label, result);
		send_boards(g, me);
		send_boards(g, en);
		end_game(gi, me, "все корабли соперника потоплены");
		return;
	}

	if (!hit)
		g->turn = en;
	(void)sunk;
	send_to(ci, "\nВы стреляете %s: %s\n", label, result);
	send_boards(g, me);
	send_to(g->player[en], "\nСоперник стреляет %s: %s\n", label, result);
	send_boards(g, en);
	send_to(ci, g->turn == me ? "Ваш ход снова.\n" : "Ход соперника. Ждите...\n");
	send_to(g->player[en], g->turn == en ? "Ваш ход.\n" : "Ход соперника. Ждите...\n");
}

static void handle_leave(int ci) {
	Client *c = &clients[ci];
	if (c->game < 0) { send_to(ci, "Вы не в игре.\n"); return; }
	Game *g = &games[c->game];
	if (g->playing) { send_to(ci, "Игра уже идет. Чтобы сдаться, введите: surrender\n"); return; }
	g->used = 0;
	c->game = -1;
	send_to(ci, "Игра '%s' отменена.\n", g->name);
}

static void handle_surrender(int ci) {
	Client *c = &clients[ci];
	if (c->game < 0 || !games[c->game].playing) { send_to(ci, "Вы сейчас не играете.\n"); return; }
	Game *g = &games[c->game];
	int me = (g->player[0] == ci) ? 0 : 1;
	end_game(c->game, 1 - me, "соперник сдался");
}


static void process_line(char *line) {
	int pid = 0;
	char cmd[16] = "";
	char arg[MAX_LINE] = "";
	if (sscanf(line, "%d %15s %199[^\n]", &pid, cmd, arg) < 2 || pid <= 0)
		return;
	size_t len = strlen(arg);
	while (len > 0 && (arg[len - 1] == ' ' || arg[len - 1] == '\r'))
		arg[--len] = '\0';
	if (strcmp(cmd, "HELLO") == 0) {
		handle_hello((pid_t)pid, arg);
		return;
	}
	int ci = find_client((pid_t)pid);
	if (ci < 0)
		return;
	if (strcmp(cmd, "CREATE") == 0)         handle_create(ci, arg);
	else if (strcmp(cmd, "JOIN") == 0)      handle_join(ci, arg);
	else if (strcmp(cmd, "LIST") == 0)      handle_list(ci);
	else if (strcmp(cmd, "STATS") == 0)     handle_stats(ci);
	else if (strcmp(cmd, "SHOT") == 0)      handle_shot(ci, arg);
	else if (strcmp(cmd, "LEAVE") == 0)     handle_leave(ci);
	else if (strcmp(cmd, "SURRENDER") == 0) handle_surrender(ci);
	else if (strcmp(cmd, "QUIT") == 0)      drop_client(ci, "quit");
	else                                    send_to(ci, "Неизвестная команда.\n");
}

static void on_signal(int sig) {
	(void)sig;
	stop_flag = 1;
}

int main(int argc, char **argv) {
	if (argc > 1)
		server_path = argv[1];
	if (argc > 2)
		stats_path = argv[2];
	setvbuf(stdout, NULL, _IOLBF, 0);
	signal(SIGPIPE, SIG_IGN);
	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_signal;
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	rng_seed();
	for (int i = 0; i < MAX_CLIENTS; ++i) clients[i].game = -1;
	load_stats();
	unlink(server_path);
	if (mkfifo(server_path, 0622) == -1) {
		fprintf(stderr, "error: cannot create %s: %s\n", server_path, strerror(errno));
		return 1;
	}
	chmod(server_path, 0622);
	int rfd = open(server_path, O_RDONLY | O_NONBLOCK);
	int dummy = open(server_path, O_WRONLY);
	if (rfd < 0 || dummy < 0) {
		fprintf(stderr, "error: cannot open %s: %s\n", server_path, strerror(errno));
		unlink(server_path);
		return 1;
	}
	printf("[server] started, listening on %s (statistics: %s)\n", server_path, stats_path);
	static char inbuf[16384];
	size_t inlen = 0;
	while (!stop_flag) {
		struct pollfd p = {rfd, POLLIN, 0};
		int r = poll(&p, 1, 1000);
		if (r > 0 && (p.revents & POLLIN)) {
			ssize_t n = read(rfd, inbuf + inlen, sizeof(inbuf) - inlen - 1);
			if (n > 0) {
				inlen += (size_t)n;
				size_t start = 0;
				for (size_t i = 0; i < inlen; ++i) {
					if (inbuf[i] == '\n') {
						inbuf[i] = '\0';
						process_line(inbuf + start);
						reap_dead();
						start = i + 1;
					}
				}
				memmove(inbuf, inbuf + start, inlen - start);
				inlen -= start;
				if (inlen >= sizeof(inbuf) - 1)
					inlen = 0;
			}
		}
		check_alive();
	}
	printf("[server] stopping...\n");
	for (int i = 0; i < MAX_CLIENTS; ++i) {
		if (clients[i].used && !clients[i].dead) {
			send_to(i, "Сервер остановлен.\n!QUIT\n");
			close(clients[i].wfd);
		}
	}
	save_stats();
	close(rfd);
	close(dummy);
	unlink(server_path);
	return 0;
}
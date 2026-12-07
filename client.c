#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "common.h"

static int srv_fd = -1;
static int reply_fd = -1;
static char reply_path[128];
static volatile sig_atomic_t quit_flag = 0;

static void out(const char *s) {
	ssize_t w = write(STDOUT_FILENO, s, strlen(s));
	(void)w;
}

static void cleanup(void) {
	if (reply_fd >= 0)
		close(reply_fd);
	if (srv_fd >= 0)
		close(srv_fd);
	if (reply_path[0] != '\0')
		unlink(reply_path);
}

static void on_signal(int sig) {
	(void)sig;
	quit_flag = 1;
}

static int send_cmd(const char *cmd, const char *arg) {
	char buf[MAX_LINE + 64];
	int n = snprintf(buf, sizeof(buf), "%d %s%s%s\n", (int)getpid(), cmd, arg[0] ? " " : "", arg);
	if (n <= 0 || n >= (int)sizeof(buf))
		return -1;
	if (write(srv_fd, buf, (size_t)n) != n) {
		out("Сервер недоступен.\n");
		return -1;
	}
	return 0;
}

static void print_help(void) {
	out("Команды:\n"
	    "  create <имя>   создать игру и ждать соперника\n"
	    "  join <имя>     присоединиться к игре по имени\n"
	    "  list           список игр на сервере\n"
	    "  stats          моя статистика (победы / поражения)\n"
	    "  B5             выстрел в клетку (или: shot B5)\n"
	    "  surrender      сдаться в идущей игре\n"
	    "  leave          отменить созданную игру (пока нет соперника)\n"
	    "  help           эта подсказка\n"
	    "  quit           выход\n");
}

static int read_login_line(char *buf, size_t cap) {
	size_t n = 0;
	char c;
	while (n + 1 < cap) {
		ssize_t r = read(STDIN_FILENO, &c, 1);
		if (r <= 0)
			return 0;
		if (c == '\n')
			break;
		buf[n++] = c;
	}
	buf[n] = '\0';
	return 1;
}

static int is_coord(const char *s) {
	if (!isalpha((unsigned char)s[0]) || s[1] == '\0')
		return 0;
	for (const char *p = s + 1; *p; ++p) {
		if (!isdigit((unsigned char)*p))
			return 0;
	}
	return 1;
}

static int handle_input(char *line) {
	while (*line == ' ' || *line == '\t') ++line;
	size_t len = strlen(line);
	while (len > 0 && (line[len - 1] == ' ' || line[len - 1] == '\r' || line[len - 1] == '\t'))
		line[--len] = '\0';
	if (len == 0)
		return 0;
	char word[32] = "";
	char arg[MAX_LINE] = "";
	sscanf(line, "%31s %199[^\n]", word, arg);
	for (char *p = word; *p; ++p)
		*p = (char)tolower((unsigned char)*p);
	if (strcmp(word, "quit") == 0 || strcmp(word, "exit") == 0) {
		send_cmd("QUIT", "");
		return 1;
	}
	if (strcmp(word, "help") == 0) { print_help(); return 0; }
	if (strcmp(word, "create") == 0) { send_cmd("CREATE", arg); return 0; }
	if (strcmp(word, "join") == 0) { send_cmd("JOIN", arg); return 0; }
	if (strcmp(word, "list") == 0) { send_cmd("LIST", ""); return 0; }
	if (strcmp(word, "stats") == 0) { send_cmd("STATS", ""); return 0; }
	if (strcmp(word, "leave") == 0) { send_cmd("LEAVE", ""); return 0; }
	if (strcmp(word, "surrender") == 0) { send_cmd("SURRENDER", ""); return 0; }
	if (strcmp(word, "shot") == 0) { send_cmd("SHOT", arg); return 0; }
	if (is_coord(word) && arg[0] == '\0') { send_cmd("SHOT", word); return 0; }
	out("Неизвестная команда. Введите help.\n");
	return 0;
}

int main(int argc, char **argv) {
	const char *server_path = argc > 1 ? argv[1] : SERVER_FIFO_DEFAULT;
	signal(SIGPIPE, SIG_IGN);
	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_signal;
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	srv_fd = open(server_path, O_WRONLY | O_NONBLOCK);
	if (srv_fd < 0) {
		out("Не удалось подключиться: сервер не запущен.\n");
		return 1;
	}
	snprintf(reply_path, sizeof(reply_path), CLIENT_FIFO_FMT, (int)getpid());
	unlink(reply_path);
	if (mkfifo(reply_path, 0600) == -1) {
		out("Ошибка: не удалось создать pipe для ответов.\n");
		reply_path[0] = '\0';
		cleanup();
		return 1;
	}
	reply_fd = open(reply_path, O_RDWR | O_NONBLOCK);
	if (reply_fd < 0) {
		out("Ошибка: не удалось открыть pipe для ответов.\n");
		cleanup();
		return 1;
	}
	char login[MAX_LINE];
	for (;;) {
		out("Введите логин: ");
		if (!read_login_line(login, sizeof(login))) {
			cleanup();
			return 0;
		}
		if (valid_name(login))
			break;
		out("Логин может содержать только буквы, цифры, _ и - (до 20 символов).\n");
	}
	if (send_cmd("HELLO", login) == -1) {
		cleanup();
		return 1;
	}
	print_help();

	char inbuf[2048];
	size_t inlen = 0;
	char rbuf[8192];
	size_t rlen = 0;
	int done = 0;
	while (!done && !quit_flag) {
		struct pollfd fds[2] = {{STDIN_FILENO, POLLIN, 0}, {reply_fd, POLLIN, 0}};
		int r = poll(fds, 2, -1);
		if (r < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (fds[1].revents & POLLIN) {
			ssize_t n = read(reply_fd, rbuf + rlen, sizeof(rbuf) - rlen - 1);
			if (n > 0) {
				rlen += (size_t)n;
				size_t start = 0;
				for (size_t i = 0; i < rlen; ++i) {
					if (rbuf[i] != '\n')
						continue;
					rbuf[i] = '\0';
					if (strcmp(rbuf + start, "!QUIT") == 0) {
						done = 1;
					} else {
						out(rbuf + start);
						out("\n");
					}
					start = i + 1;
				}
				memmove(rbuf, rbuf + start, rlen - start);
				rlen -= start;
				if (rlen >= sizeof(rbuf) - 1)
					rlen = 0;
			}
		}
		if (!done && (fds[0].revents & (POLLIN | POLLHUP))) {
			ssize_t n = read(STDIN_FILENO, inbuf + inlen, sizeof(inbuf) - inlen - 1);
			if (n <= 0) { // конец ввода (Ctrl-D)
				send_cmd("QUIT", "");
				break;
			}
			inlen += (size_t)n;
			size_t start = 0;
			for (size_t i = 0; i < inlen && !done; ++i) {
				if (inbuf[i] != '\n')
					continue;
				inbuf[i] = '\0';
				if (handle_input(inbuf + start))
					done = 1;
				start = i + 1;
			}
			memmove(inbuf, inbuf + start, inlen - start);
			inlen -= start;
			if (inlen >= sizeof(inbuf) - 1)
				inlen = 0;
		}
	}
	if (quit_flag)
		send_cmd("QUIT", "");
	cleanup();
	return 0;
}

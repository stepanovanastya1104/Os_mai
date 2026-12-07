#ifndef COMMON_H
#define COMMON_H

#define SERVER_FIFO_DEFAULT "/tmp/battleship_server.fifo"
#define CLIENT_FIFO_FMT     "/tmp/battleship_client_%d.fifo"

#define MAX_LINE      256
#define NAME_MAX_LEN  20
#define MSG_MAX       4096

static inline int valid_name(const char *s) {
	int n = 0;
	for (; s[n] != '\0'; ++n) {
		char c = s[n];
		int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
		if (!ok)
			return 0;
	}
	return n >= 1 && n <= NAME_MAX_LEN;
}
#endif

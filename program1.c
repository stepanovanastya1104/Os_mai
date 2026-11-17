#include <stdio.h>

#include "contract.h"

int main() {
	char line[256];
	while (fgets(line, sizeof(line), stdin) != NULL) {
		int cmd;
		if (sscanf(line, "%d", &cmd) != 1)
			continue;
		if (cmd == 0) {
			fprintf(stderr, "this program does not support switching implementations\n");
		} else if (cmd == 1) {
			int a, b;
			if (sscanf(line, "%d %d %d", &cmd, &a, &b) != 3) {
				fprintf(stderr, "usage: 1 a b\n");
				continue;
			}
			int result = prime_count(a, b);
			if (result < 0)
				fprintf(stderr, "error: bad arguments for prime_count\n");
			else
				printf("prime_count(%d, %d) = %d\n", a, b, result);
		} else if (cmd == 2) {
			float a, b;
			if (sscanf(line, "%d %f %f", &cmd, &a, &b) != 3) {
				fprintf(stderr, "usage: 2 a b\n");
				continue;
			}
			float result = area(a, b);
			if (result < 0.0f)
				fprintf(stderr, "error: bad arguments for area\n");
			else
				printf("area(%g, %g) = %g\n", a, b, result);
		} else {
			fprintf(stderr, "error: unknown command %d\n", cmd);
		}
		fflush(stdout);
	}
	return 0;
}

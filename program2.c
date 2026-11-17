#include <stdio.h>
#include <stdbool.h>

#include <dlfcn.h>

#include "contract.h"

static const char *paths[2];
static int current = 0;
static void *library = NULL;
static prime_count_func *fn_prime_count = NULL;
static area_func *fn_area = NULL;
static bool load_library(int index) {
	void *lib = dlopen(paths[index], RTLD_LOCAL | RTLD_NOW);
	if (lib == NULL) {
		fprintf(stderr, "error: failed to load %s: %s\n", paths[index], dlerror());
		return false;
	}
	prime_count_func *pc = dlsym(lib, "prime_count");
	area_func *ar = dlsym(lib, "area");
	if (pc == NULL || ar == NULL) {
		fprintf(stderr, "error: library %s does not implement the contracts\n", paths[index]);
		dlclose(lib);
		return false;
	}
	if (library != NULL)
		dlclose(library);
	library = lib;
	fn_prime_count = pc;
	fn_area = ar;
	current = index;
	return true;
}

int main(int argc, char **argv) {
	paths[0] = argc >= 3 ? argv[1] : "./libimpl1.so";
	paths[1] = argc >= 3 ? argv[2] : "./libimpl2.so";
	if (!load_library(0))
		return 1;
	fprintf(stderr, "using implementation 1 (%s)\n", paths[current]);
	char line[256];
	while (fgets(line, sizeof(line), stdin) != NULL) {
		int cmd;
		if (sscanf(line, "%d", &cmd) != 1)
			continue;
		if (cmd == 0) {
			if (load_library(1 - current))
				printf("switched to implementation %d (%s)\n", current + 1, paths[current]);
		} else if (cmd == 1) {
			int a, b;
			if (sscanf(line, "%d %d %d", &cmd, &a, &b) != 3) {
				fprintf(stderr, "usage: 1 a b\n");
				continue;
			}
			int result = fn_prime_count(a, b);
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
			float result = fn_area(a, b);
			if (result < 0.0f)
				fprintf(stderr, "error: bad arguments for area\n");
			else
				printf("area(%g, %g) = %g\n", a, b, result);
		} else {
			fprintf(stderr, "error: unknown command %d\n", cmd);
		}
		fflush(stdout);
	}
	dlclose(library);
	return 0;
}
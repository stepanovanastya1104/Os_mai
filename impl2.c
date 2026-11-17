#include "contract.h"

#define SIEVE_MAX 10000000

static unsigned char composite[SIEVE_MAX + 1];

int prime_count(int a, int b) {
	if (a < 1 || b < a || b > SIEVE_MAX)
		return -1;
	for (int i = 0; i <= b; ++i)
		composite[i] = 0;
	composite[0] = 1;
	composite[1] = 1;
	for (long long i = 2; i * i <= b; ++i) {
		if (composite[i])
			continue;
		for (long long j = i * i; j <= b; j += i)
			composite[j] = 1;
	}
	int count = 0;
	for (int n = a; n <= b; ++n) {
		if (!composite[n])
			++count;
	}
	return count;
}

float area(float a, float b) {
	if (a < 0.0f || b < 0.0f)
		return -1.0f;
	return a * b / 2.0f;
}

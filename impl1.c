#include "contract.h"


int prime_count(int a, int b) {
	if (a < 1 || b < a)
		return -1;
	int count = 0;
	for (int n = a; n <= b; ++n) {
		if (n < 2)
			continue;
		int is_prime = 1;
		for (int d = 2; d < n; ++d) {
			if (n % d == 0) {
				is_prime = 0;
				break;
			}
		}
		if (is_prime)
			++count;
	}
	return count;
}

float area(float a, float b) {
	if (a < 0.0f || b < 0.0f)
		return -1.0f;
	return a * b;
}

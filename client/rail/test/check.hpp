#pragma once

#include <cstdio>
#include <cstdlib>

/* Tests also have to fail in release builds, where assert() does nothing. */
#define CHECK(condition)                                                                        \
	do                                                                                          \
	{                                                                                           \
		if (!(condition))                                                                       \
		{                                                                                       \
			(void)fprintf(stderr, "%s:%d: %s: %s\n", __FILE__, __LINE__, __func__, #condition); \
			exit(EXIT_FAILURE);                                                                 \
		}                                                                                       \
	} while (0)

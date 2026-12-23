/* Moved blocks and changed tiles (shadow_move.c): a client that does the moves and takes the
 * tiles shows the picture of the server exactly, and a moved block costs little more than what
 * came into view. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <winpr/wtypes.h>
#include <winpr/assert.h>
#include <winpr/cast.h>
#include <freerdp/codec/region.h>

#include "../shadow_move.h"

#define MARGIN 5u

typedef struct
{
	UINT32 width;
	UINT32 height;
	UINT32 step; /* in pixels */
	UINT32* server;
	UINT32* client;
	SHADOW_MOVE_CONTEXT* context;
	UINT32 moves;
	size_t sent; /* pixels encoded for the last frame */
} Screen;

static UINT32 seed = 1;

static UINT32 next_random(void)
{
	seed = seed * 1664525u + 1013904223u;
	return seed >> 8;
}

static void screen_free(Screen* screen)
{
	free(screen->server);
	free(screen->client);
	shadow_move_context_free(screen->context);
}

static BOOL screen_init(Screen* screen, UINT32 width, UINT32 height)
{
	const Screen empty = WINPR_C_ARRAY_INIT;
	*screen = empty;
	screen->width = width;
	screen->height = height;
	screen->step = width + MARGIN;
	screen->server = calloc((size_t)screen->step * height, sizeof(UINT32));
	screen->client = calloc((size_t)screen->step * height, sizeof(UINT32));
	screen->context = shadow_move_context_new(width, height);
	return screen->server && screen->client && screen->context;
}

/* lines of text: rows with content and, between them, blank ones */
static void fill(Screen* screen, UINT32 left, UINT32 top, UINT32 right, UINT32 bottom)
{
	for (UINT32 y = top; y < bottom; y++)
	{
		for (UINT32 x = left; x < right; x++)
			screen->server[(size_t)y * screen->step + x] =
			    ((y % 20) < 12) ? next_random() : 0xFFFFFFu;
	}
}

static void scroll(Screen* screen, UINT32 left, UINT32 top, UINT32 right, UINT32 bottom, INT32 by)
{
	const UINT32 distance = (UINT32)abs(by);
	const size_t length = (size_t)(right - left) * sizeof(UINT32);
	for (UINT32 index = 0; index < bottom - top - distance; index++)
	{
		const UINT32 to = (by > 0) ? bottom - 1 - index : top + index;
		const UINT32 from = (by > 0) ? to - distance : to + distance;
		memcpy(&screen->server[(size_t)to * screen->step + left],
		       &screen->server[(size_t)from * screen->step + left], length);
	}
	if (by > 0)
		fill(screen, left, top, right, top + distance);
	else
		fill(screen, left, bottom - distance, right, bottom);
}

static BOOL update(Screen* screen, const RECTANGLE_16* damage, const char* what)
{
	SHADOW_MOVE moves[SHADOW_MOVE_MAX] = WINPR_C_ARRAY_INIT;
	BOOL rc = FALSE;
	REGION16 region;
	REGION16 residual;
	region16_init(&region);
	region16_init(&residual);
	screen->sent = 0;

	if (!region16_union_rect(&region, &region, damage) ||
	    !shadow_move_plan(screen->context, (const BYTE*)screen->server,
	                      screen->step * (UINT32)sizeof(UINT32), &region, moves, &screen->moves,
	                      &residual))
		goto out;

	for (UINT32 index = 0; index < screen->moves; index++)
	{
		const RECTANGLE_16* src = &moves[index].src;
		const RECTANGLE_16* dest = &moves[index].dest;
		const UINT32 rows = (UINT32)dest->bottom - dest->top;
		if ((src->right > screen->width) || (src->bottom > screen->height) ||
		    (dest->right > screen->width) || (dest->bottom > screen->height) ||
		    (src->right - src->left != dest->right - dest->left) ||
		    (src->bottom - src->top != dest->bottom - dest->top) || (dest->right <= dest->left) ||
		    (dest->bottom <= dest->top))
		{
			(void)fprintf(stderr, "%s: move %" PRIu32 " is not within the surface\n", what, index);
			goto out;
		}
		for (UINT32 row = 0; row < rows; row++)
		{
			const UINT32 y = (dest->top > src->top) ? rows - 1 - row : row;
			memmove(&screen->client[(size_t)(dest->top + y) * screen->step + dest->left],
			        &screen->client[(size_t)(src->top + y) * screen->step + src->left],
			        ((size_t)dest->right - dest->left) * sizeof(UINT32));
		}
	}

	UINT32 count = 0;
	const RECTANGLE_16* rects = region16_rects(&residual, &count);
	for (UINT32 index = 0; index < count; index++)
	{
		const RECTANGLE_16* rect = &rects[index];
		for (UINT32 y = rect->top; y < rect->bottom; y++)
			memcpy(&screen->client[(size_t)y * screen->step + rect->left],
			       &screen->server[(size_t)y * screen->step + rect->left],
			       ((size_t)rect->right - rect->left) * sizeof(UINT32));
		screen->sent += (size_t)(rect->right - rect->left) * (rect->bottom - rect->top);
	}

	for (UINT32 y = 0; y < screen->height; y++)
	{
		if (memcmp(&screen->client[(size_t)y * screen->step],
		           &screen->server[(size_t)y * screen->step], screen->width * sizeof(UINT32)) != 0)
		{
			(void)fprintf(stderr, "%s: the client's row %" PRIu32 " is wrong\n", what, y);
			goto out;
		}
	}
	rc = TRUE;

out:
	region16_uninit(&region);
	region16_uninit(&residual);
	return rc;
}

static void put(Screen* screen, const UINT32* picture, UINT32 left, UINT32 top, UINT32 width,
                UINT32 height)
{
	for (UINT32 y = 0; y < height; y++)
		memcpy(&screen->server[(size_t)(top + y) * screen->step + left],
		       &picture[(size_t)y * width], width * sizeof(UINT32));
}

static BOOL expect(BOOL ok, const Screen* screen, const char* what)
{
	if (!ok)
		(void)fprintf(stderr, "%s: %" PRIu32 " moves, %" PRIuz " pixels sent\n", what,
		              screen->moves, screen->sent);
	return ok;
}

static BOOL test_steps(void)
{
	Screen screen;
	BOOL rc = FALSE;
	const RECTANGLE_16 all = { .left = 0, .top = 0, .right = 1300, .bottom = 1000 };
	const RECTANGLE_16 page = { .left = 200, .top = 100, .right = 1100, .bottom = 900 };
	const RECTANGLE_16 dot = { .left = 640, .top = 500, .right = 641, .bottom = 501 };
	const size_t area = (size_t)900 * 800;

	if (!screen_init(&screen, all.right, all.bottom))
		goto out;
	fill(&screen, 0, 0, all.right, all.bottom);
	if (!update(&screen, &all, "first") ||
	    !expect((screen.moves == 0) && (screen.sent == (size_t)1300 * 1000), &screen, "first"))
		goto out;
	if (!update(&screen, &all, "same") ||
	    !expect((screen.moves == 0) && (screen.sent == 0), &screen, "same"))
		goto out;

	screen.server[(size_t)500 * screen.step + 640] ^= 0x10101;
	if (!update(&screen, &dot, "dot") ||
	    !expect((screen.moves == 0) && (screen.sent == 64 * 64), &screen, "dot"))
		goto out;

	const INT32 distances[] = { -3, 3, -57, 57, -120, 240, -400 };
	for (size_t index = 0; index < ARRAYSIZE(distances); index++)
	{
		const size_t fresh = (size_t)900 * (size_t)abs(distances[index]);
		scroll(&screen, page.left, page.top, page.right, page.bottom, distances[index]);
		/* the columns at the sides are half scrolled, the tiles at the ends whole */
		if (!update(&screen, &page, "scroll") ||
		    !expect((screen.moves > 0) && (screen.sent < fresh + area / 2), &screen, "scroll"))
			goto out;
	}

	/* a client that lost its picture gets all of it, moves or not */
	shadow_move_context_invalidate(screen.context);
	memset(screen.client, 0, (size_t)screen.step * screen.height * sizeof(UINT32));
	scroll(&screen, page.left, page.top, page.right, page.bottom, -40);
	if (!update(&screen, &dot, "forgotten") ||
	    !expect((screen.moves == 0) && (screen.sent == (size_t)1300 * 1000), &screen, "forgotten"))
		goto out;
	rc = TRUE;

out:
	screen_free(&screen);
	return rc;
}

/* A window dragged over a background, with a frame that changes, as a shadow does */
static BOOL test_drag(void)
{
	Screen screen;
	BOOL rc = FALSE;
	const UINT32 width = 700;
	const UINT32 height = 500;
	const RECTANGLE_16 all = { .left = 0, .top = 0, .right = 1500, .bottom = 1100 };
	const size_t area = (size_t)all.right * all.bottom;
	UINT32* back = calloc(area, sizeof(UINT32));
	UINT32* window = calloc((size_t)width * height, sizeof(UINT32));

	if (!screen_init(&screen, all.right, all.bottom) || !back || !window)
		goto out;
	for (size_t index = 0; index < area; index++)
		back[index] = next_random();
	for (UINT32 y = 0; y < height; y++)
	{
		for (UINT32 x = 0; x < width; x++)
			window[(size_t)y * width + x] = ((y % 18) < 11) ? (next_random() >> 16) % 4 : 0xFFFFFFu;
	}

	INT32 x = 300;
	INT32 y = 200;
	put(&screen, back, 0, 0, all.right, all.bottom);
	put(&screen, window, (UINT32)x, (UINT32)y, width, height);
	if (!update(&screen, &all, "window"))
		goto out;

	const INT32 steps[][2] = { { 3, 0 }, { -7, 5 }, { 64, -32 }, { 90, 61 },   { -201, -90 },
		                       { 1, 1 }, { 0, 40 }, { -33, -1 }, { 500, 300 }, { -500, -7 } };
	for (size_t index = 0; index < ARRAYSIZE(steps); index++)
	{
		x += steps[index][0];
		y += steps[index][1];
		put(&screen, back, 0, 0, all.right, all.bottom);
		for (INT32 row = y - 6; row < y + (INT32)height + 6; row++)
		{
			for (INT32 column = x - 6; column < x + (INT32)width + 6; column++)
				screen.server[(size_t)row * screen.step + (size_t)column] ^= 0x40404;
		}
		put(&screen, window, (UINT32)x, (UINT32)y, width, height);

		/* what was uncovered and a ring of tiles around the window */
		const size_t dx = (size_t)abs(steps[index][0]);
		const size_t dy = (size_t)abs(steps[index][1]);
		const size_t uncovered = MIN(dx * height + dy * width, (size_t)width * height);
		const size_t ring = (size_t)2 * 2 * 64 * (width + height + 256);
		if (!update(&screen, &all, "drag") ||
		    !expect((screen.moves > 0) && (screen.sent < uncovered + ring), &screen, "drag"))
			goto out;
	}
	rc = TRUE;

out:
	free(back);
	free(window);
	screen_free(&screen);
	return rc;
}

static void add_damage(RECTANGLE_16* damage, UINT32 left, UINT32 top, UINT32 right, UINT32 bottom)
{
	damage->left = WINPR_ASSERTING_INT_CAST(UINT16, MIN(damage->left, left));
	damage->top = WINPR_ASSERTING_INT_CAST(UINT16, MIN(damage->top, top));
	damage->right = WINPR_ASSERTING_INT_CAST(UINT16, MAX(damage->right, right));
	damage->bottom = WINPR_ASSERTING_INT_CAST(UINT16, MAX(damage->bottom, bottom));
}

/* Anything, many times over: the client is never wrong */
static BOOL test_random(UINT32 width, UINT32 height, UINT32 rounds)
{
	Screen screen;
	BOOL rc = FALSE;
	UINT32 moved = 0;
	const RECTANGLE_16 all = { .left = 0,
		                       .top = 0,
		                       .right = WINPR_ASSERTING_INT_CAST(UINT16, width),
		                       .bottom = WINPR_ASSERTING_INT_CAST(UINT16, height) };

	if (!screen_init(&screen, width, height))
		goto out;
	fill(&screen, 0, 0, width, height);
	for (UINT32 round = 0; round < rounds; round++)
	{
		const UINT32 changes = 1 + next_random() % 3;
		RECTANGLE_16 damage = { .left = all.right, .top = all.bottom, .right = 0, .bottom = 0 };
		for (UINT32 change = 0; change < changes; change++)
		{
			const UINT32 left = next_random() % (width - 1);
			const UINT32 top = next_random() % (height - 1);
			const UINT32 right = left + 1 + next_random() % (width - left);
			const UINT32 bottom = top + 1 + next_random() % (height - top);
			const UINT32 rows = MIN(bottom, height) - top;
			const UINT32 kind = next_random() % 6;
			if ((kind < 2) && (rows > 2))
			{
				/* any part of the screen, copied to any place */
				const UINT32 columns = MIN(right, width) - left;
				UINT32* part = calloc((size_t)columns * rows, sizeof(UINT32));
				if (!part)
					goto out;
				for (UINT32 y = 0; y < rows; y++)
					memcpy(&part[(size_t)y * columns],
					       &screen.server[(size_t)(top + y) * screen.step + left],
					       columns * sizeof(UINT32));
				const UINT32 x = next_random() % (width - columns + 1);
				const UINT32 y = next_random() % (height - rows + 1);
				put(&screen, part, x, y, columns, rows);
				free(part);
				add_damage(&damage, x, y, x + columns, y + rows);
			}
			else if ((rows > 2) && (kind < 5))
			{
				const INT32 by = (INT32)(1 + next_random() % (rows - 1));
				scroll(&screen, left, top, MIN(right, width), top + rows,
				       (next_random() % 2) ? by : -by);
			}
			else
				fill(&screen, left, top, MIN(right, width), top + rows);
			add_damage(&damage, left, top, MIN(right, width), top + rows);
		}
		if (!update(&screen, &damage, "random"))
		{
			(void)fprintf(stderr, "%" PRIu32 "x%" PRIu32 ", round %" PRIu32 "\n", width, height,
			              round);
			goto out;
		}
		moved += screen.moves;
	}
	/* a small screen seldom changes enough to look for a move */
	rc = expect((width < 1000) || (moved > 0), &screen, "random: never a move");

out:
	screen_free(&screen);
	return rc;
}

int TestShadowMove(int argc, char* argv[])
{
	WINPR_UNUSED(argc);
	WINPR_UNUSED(argv);

	if (shadow_move_context_new(0, 10) || shadow_move_context_new(10, 0) ||
	    shadow_move_context_matches(nullptr, 1, 1))
		return -1;
	if (!test_steps())
		return -2;
	if (!test_drag())
		return -4;
	if (!test_random(1000, 700, 400) || !test_random(64, 300, 200) || !test_random(131, 65, 200) ||
	    !test_random(2, 2, 20))
		return -3;
	return 0;
}

/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * Shadow server: scrolled blocks and changed tiles
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include <freerdp/config.h>

#include <stdlib.h>
#include <string.h>

#include <winpr/assert.h>
#include <winpr/cast.h>

#include "shadow_move.h"

#define TILE 64u
#define BYTES_PER_PIXEL 4u

/* Looking for a move is worth it from this many changed rows of a column on (four tiles), and a
 * move from this many that it saves */
#define MIN_CHANGED 256u
#define MIN_GAIN 128u

/* A run shorter than this in one column is not moved */
#define MIN_RUN 32u

#define NO_ROW UINT32_MAX
#define DUPLICATE_ROW (UINT32_MAX - 1)

typedef struct
{
	UINT64 hash;
	UINT32 row;
} MOVE_SLOT;

typedef struct
{
	UINT32 top;
	UINT32 bottom;
} MOVE_RUN;

struct shadow_move_context
{
	UINT32 width;
	UINT32 height;
	UINT32 columns;
	UINT32 tileRows;

	/* a column of 64 pixels after the other, height hashes each; 0: not known */
	UINT64* shown;
	UINT64* wanted;

	BYTE* tiles;      /* the damaged tiles */
	UINT32* votes;    /* 2 * height: for each distance, how many rows moved by it */
	MOVE_SLOT* slots; /* the rows of one column by their hash */
	UINT32 slotMask;
	MOVE_RUN* runs; /* for each column, up to maxRuns */
	UINT32* numRuns;
	UINT32 maxRuns;
};

void shadow_move_context_free(SHADOW_MOVE_CONTEXT* context)
{
	if (!context)
		return;
	free(context->shown);
	free(context->wanted);
	free(context->tiles);
	free(context->votes);
	free(context->slots);
	free(context->runs);
	free(context->numRuns);
	free(context);
}

SHADOW_MOVE_CONTEXT* shadow_move_context_new(UINT32 width, UINT32 height)
{
	if ((width == 0) || (height == 0) || (width > UINT16_MAX) || (height > UINT16_MAX))
		return nullptr;

	SHADOW_MOVE_CONTEXT* context = calloc(1, sizeof(SHADOW_MOVE_CONTEXT));
	if (!context)
		return nullptr;

	context->width = width;
	context->height = height;
	context->columns = (width + TILE - 1) / TILE;
	context->tileRows = (height + TILE - 1) / TILE;
	context->maxRuns = height / MIN_RUN + 1;

	UINT32 slots = 1;
	while (slots < height * 2)
		slots *= 2;
	context->slotMask = slots - 1;

	const size_t rows = (size_t)context->columns * height;
	context->shown = calloc(rows, sizeof(UINT64));
	context->wanted = calloc(rows, sizeof(UINT64));
	context->tiles = calloc((size_t)context->columns * context->tileRows, sizeof(BYTE));
	context->votes = calloc((size_t)height * 2, sizeof(UINT32));
	context->slots = calloc(slots, sizeof(MOVE_SLOT));
	context->runs = calloc((size_t)context->columns * context->maxRuns, sizeof(MOVE_RUN));
	context->numRuns = calloc(context->columns, sizeof(UINT32));
	if (!context->shown || !context->wanted || !context->tiles || !context->votes ||
	    !context->slots || !context->runs || !context->numRuns)
	{
		shadow_move_context_free(context);
		return nullptr;
	}
	return context;
}

BOOL shadow_move_context_matches(const SHADOW_MOVE_CONTEXT* context, UINT32 width, UINT32 height)
{
	return context && (context->width == width) && (context->height == height);
}

void shadow_move_context_invalidate(SHADOW_MOVE_CONTEXT* context)
{
	WINPR_ASSERT(context);
	memset(context->shown, 0, sizeof(UINT64) * context->columns * context->height);
}

static UINT64 move_hash(const BYTE* data, size_t length)
{
	UINT64 hash = 0x9E3779B97F4A7C15ull;
	for (; length >= sizeof(UINT64); length -= sizeof(UINT64), data += sizeof(UINT64))
	{
		UINT64 word = 0;
		memcpy(&word, data, sizeof(word));
		hash = (hash ^ word) * 0xD6E8FEB86659FD93ull;
		hash ^= hash >> 32;
	}
	if (length > 0)
	{
		UINT64 word = 0;
		memcpy(&word, data, length);
		hash = (hash ^ word) * 0xD6E8FEB86659FD93ull;
		hash ^= hash >> 32;
	}
	return (hash == 0) ? 1 : hash;
}

/* The hashes of what the client is to show: those of the damaged tiles are new. Returns how many
 * rows of a column changed. */
static UINT32 move_hash_damage(SHADOW_MOVE_CONTEXT* context, const BYTE* data, UINT32 step,
                               const REGION16* damage)
{
	memset(context->tiles, 0, (size_t)context->columns * context->tileRows);
	memcpy(context->wanted, context->shown, sizeof(UINT64) * context->columns * context->height);

	UINT32 numRects = 0;
	const RECTANGLE_16* rects = region16_rects(damage, &numRects);
	for (UINT32 index = 0; index < numRects; index++)
	{
		const RECTANGLE_16* rect = &rects[index];
		const UINT32 right = MIN(rect->right, context->width);
		const UINT32 bottom = MIN(rect->bottom, context->height);
		if ((rect->left >= right) || (rect->top >= bottom))
			continue;
		for (UINT32 ty = rect->top / TILE; ty <= (bottom - 1) / TILE; ty++)
		{
			for (UINT32 tx = rect->left / TILE; tx <= (right - 1) / TILE; tx++)
				context->tiles[(size_t)ty * context->columns + tx] = 1;
		}
	}

	UINT32 changed = 0;
	for (UINT32 y = 0; y < context->height; y++)
	{
		const BYTE* line = &data[(size_t)y * step];
		const BYTE* tiles = &context->tiles[(size_t)(y / TILE) * context->columns];
		for (UINT32 column = 0; column < context->columns; column++)
		{
			if (!tiles[column])
				continue;
			const UINT32 left = column * TILE;
			const UINT32 width = MIN(TILE, context->width - left);
			const size_t row = (size_t)column * context->height + y;
			context->wanted[row] =
			    move_hash(&line[(size_t)left * BYTES_PER_PIXEL], (size_t)width * BYTES_PER_PIXEL);
			if (context->wanted[row] != context->shown[row])
				changed++;
		}
	}
	return changed;
}

static MOVE_SLOT* move_slot(SHADOW_MOVE_CONTEXT* context, UINT64 hash)
{
	UINT32 index = (UINT32)(hash >> 20) & context->slotMask;
	while ((context->slots[index].hash != 0) && (context->slots[index].hash != hash))
		index = (index + 1) & context->slotMask;
	return &context->slots[index];
}

/* The distance most of the changed rows moved down by (negative: up), 0 for none. Only rows that
 * are there once in their column count: blank ones and patterns fit many distances. */
static INT32 move_distance(SHADOW_MOVE_CONTEXT* context)
{
	const UINT32 height = context->height;
	memset(context->votes, 0, sizeof(UINT32) * height * 2);

	for (UINT32 column = 0; column < context->columns; column++)
	{
		const UINT64* shown = &context->shown[(size_t)column * height];
		const UINT64* wanted = &context->wanted[(size_t)column * height];

		UINT32 changed = 0;
		for (UINT32 y = 0; y < height; y++)
			changed += (shown[y] != wanted[y]) ? 1 : 0;
		if (changed < MIN_RUN)
			continue;

		memset(context->slots, 0, sizeof(MOVE_SLOT) * ((size_t)context->slotMask + 1));
		for (UINT32 y = 0; y < height; y++)
		{
			if (shown[y] == 0)
				continue;
			MOVE_SLOT* slot = move_slot(context, shown[y]);
			slot->row = (slot->hash == 0) ? y : DUPLICATE_ROW;
			slot->hash = shown[y];
		}

		for (UINT32 y = 0; y < height; y++)
		{
			if (shown[y] == wanted[y])
				continue;
			const MOVE_SLOT* slot = move_slot(context, wanted[y]);
			if ((slot->hash != 0) && (slot->row != DUPLICATE_ROW))
				context->votes[height + y - slot->row]++;
		}
	}

	UINT32 best = height;
	for (UINT32 index = 0; index < height * 2; index++)
	{
		if (context->votes[index] > context->votes[best])
			best = index;
	}
	return (INT32)best - (INT32)height;
}

/* The runs of each column that the client has, distance further up */
static void move_find_runs(SHADOW_MOVE_CONTEXT* context, INT32 distance)
{
	const UINT32 height = context->height;
	const UINT32 first = (distance > 0) ? (UINT32)distance : 0;
	const UINT32 end = (distance < 0) ? height - (UINT32)-distance : height;

	for (UINT32 column = 0; column < context->columns; column++)
	{
		const UINT64* shown = &context->shown[(size_t)column * height];
		const UINT64* wanted = &context->wanted[(size_t)column * height];
		MOVE_RUN* runs = &context->runs[(size_t)column * context->maxRuns];
		UINT32 count = 0;

		UINT32 y = first;
		while (y < end)
		{
			/* from the first to the last row that changed: the others need no move */
			UINT32 top = NO_ROW;
			UINT32 bottom = 0;
			for (; (y < end) && (wanted[y] != 0) && (wanted[y] == shown[(INT32)y - distance]); y++)
			{
				if (wanted[y] == shown[y])
					continue;
				if (top == NO_ROW)
					top = y;
				bottom = y + 1;
			}
			if ((top != NO_ROW) && (bottom - top >= MIN_RUN) && (count < context->maxRuns))
			{
				runs[count].top = top;
				runs[count].bottom = bottom;
				count++;
			}
			y++;
		}
		context->numRuns[column] = count;
	}
}

/* The run of a column that has most of rows in common with run, and them with it */
static MOVE_RUN* move_neighbour(SHADOW_MOVE_CONTEXT* context, UINT32 column, const MOVE_RUN* run)
{
	MOVE_RUN* runs = &context->runs[(size_t)column * context->maxRuns];
	for (UINT32 index = 0; index < context->numRuns[column]; index++)
	{
		const UINT32 top = MAX(run->top, runs[index].top);
		const UINT32 bottom = MIN(run->bottom, runs[index].bottom);
		if (top >= bottom)
			continue;
		const UINT32 common = bottom - top;
		if ((common * 4 >= (run->bottom - run->top) * 3) &&
		    (common * 4 >= (runs[index].bottom - runs[index].top) * 3))
			return &runs[index];
	}
	return nullptr;
}

static int move_compare_down(const void* a, const void* b)
{
	const SHADOW_MOVE* one = a;
	const SHADOW_MOVE* other = b;
	return (int)other->dest.top - (int)one->dest.top;
}

static int move_compare_up(const void* a, const void* b)
{
	const SHADOW_MOVE* one = a;
	const SHADOW_MOVE* other = b;
	return (int)one->dest.top - (int)other->dest.top;
}

/* Rectangles of the runs next to each other. In a column the moves are in an order in which none
 * writes what a later one reads. */
static UINT32 move_collect(SHADOW_MOVE_CONTEXT* context, INT32 distance,
                           SHADOW_MOVE moves[SHADOW_MOVE_MAX])
{
	UINT32 count = 0;
	for (UINT32 column = 0; column < context->columns; column++)
	{
		MOVE_RUN* runs = &context->runs[(size_t)column * context->maxRuns];
		for (UINT32 index = 0; index < context->numRuns[column]; index++)
		{
			MOVE_RUN run = runs[index];
			if (run.top >= run.bottom)
				continue; /* part of a rectangle from the left */
			if (count >= SHADOW_MOVE_MAX)
				goto out;

			UINT32 right = column + 1;
			for (; right < context->columns; right++)
			{
				MOVE_RUN* next = move_neighbour(context, right, &run);
				if (!next)
					break;
				run.top = MAX(run.top, next->top);
				run.bottom = MIN(run.bottom, next->bottom);
				next->bottom = next->top;
			}

			SHADOW_MOVE* move = &moves[count++];
			move->dest.left = WINPR_ASSERTING_INT_CAST(UINT16, column * TILE);
			move->dest.right = WINPR_ASSERTING_INT_CAST(UINT16, MIN(right * TILE, context->width));
			move->dest.top = WINPR_ASSERTING_INT_CAST(UINT16, run.top);
			move->dest.bottom = WINPR_ASSERTING_INT_CAST(UINT16, run.bottom);
			move->src = move->dest;
			move->src.top = WINPR_ASSERTING_INT_CAST(UINT16, (INT32)run.top - distance);
			move->src.bottom = WINPR_ASSERTING_INT_CAST(UINT16, (INT32)run.bottom - distance);
		}
	}

out:
	qsort(moves, count, sizeof(SHADOW_MOVE), (distance > 0) ? move_compare_down : move_compare_up);
	return count;
}

/* How many changed rows of a column the moves make right */
static UINT32 move_gain(const SHADOW_MOVE_CONTEXT* context, const SHADOW_MOVE* moves, UINT32 count)
{
	UINT32 gain = 0;
	for (UINT32 index = 0; index < count; index++)
	{
		const RECTANGLE_16* dest = &moves[index].dest;
		for (UINT32 column = dest->left / TILE; column * TILE < dest->right; column++)
		{
			const size_t first = (size_t)column * context->height;
			for (UINT32 y = dest->top; y < dest->bottom; y++)
				gain += (context->shown[first + y] != context->wanted[first + y]) ? 1 : 0;
		}
	}
	return gain;
}

/* The client does the moves */
static void move_apply(SHADOW_MOVE_CONTEXT* context, const SHADOW_MOVE* moves, UINT32 count)
{
	for (UINT32 index = 0; index < count; index++)
	{
		const SHADOW_MOVE* move = &moves[index];
		const size_t rows = (size_t)move->dest.bottom - move->dest.top;
		for (UINT32 column = move->dest.left / TILE; column * TILE < move->dest.right; column++)
		{
			UINT64* shown = &context->shown[(size_t)column * context->height];
			memmove(&shown[move->dest.top], &shown[move->src.top], rows * sizeof(UINT64));
		}
	}
}

static BOOL move_tile_differs(const SHADOW_MOVE_CONTEXT* context, UINT32 tx, UINT32 ty)
{
	const UINT32 top = ty * TILE;
	const UINT32 rows = MIN(TILE, context->height - top);
	const size_t first = (size_t)tx * context->height + top;
	return memcmp(&context->shown[first], &context->wanted[first], rows * sizeof(UINT64)) != 0;
}

/* The tiles that are still not what they should be */
static BOOL move_residual(const SHADOW_MOVE_CONTEXT* context, REGION16* residual)
{
	for (UINT32 ty = 0; ty < context->tileRows; ty++)
	{
		UINT32 tx = 0;
		while (tx < context->columns)
		{
			const UINT32 left = tx;
			while ((tx < context->columns) && move_tile_differs(context, tx, ty))
				tx++;
			if (tx > left)
			{
				const RECTANGLE_16 rect = {
					.left = WINPR_ASSERTING_INT_CAST(UINT16, left * TILE),
					.top = WINPR_ASSERTING_INT_CAST(UINT16, ty * TILE),
					.right = WINPR_ASSERTING_INT_CAST(UINT16, MIN(tx * TILE, context->width)),
					.bottom =
					    WINPR_ASSERTING_INT_CAST(UINT16, MIN((ty + 1) * TILE, context->height))
				};
				if (!region16_union_rect(residual, residual, &rect))
					return FALSE;
			}
			tx++;
		}
	}
	return TRUE;
}

BOOL shadow_move_plan(SHADOW_MOVE_CONTEXT* context, const BYTE* data, UINT32 step,
                      const REGION16* damage, SHADOW_MOVE moves[SHADOW_MOVE_MAX], UINT32* numMoves,
                      REGION16* residual)
{
	WINPR_ASSERT(context);
	WINPR_ASSERT(data);
	WINPR_ASSERT(damage);
	WINPR_ASSERT(moves);
	WINPR_ASSERT(numMoves);
	WINPR_ASSERT(residual);
	WINPR_ASSERT(step >= context->width * BYTES_PER_PIXEL);

	*numMoves = 0;
	region16_clear(residual);

	const UINT32 changed = move_hash_damage(context, data, step, damage);
	if (changed == 0)
		return TRUE;

	if (changed >= MIN_CHANGED)
	{
		const INT32 distance = move_distance(context);
		if (distance != 0)
		{
			move_find_runs(context, distance);
			const UINT32 count = move_collect(context, distance, moves);
			if (move_gain(context, moves, count) >= MIN_GAIN)
			{
				move_apply(context, moves, count);
				*numMoves = count;
			}
		}
	}

	if (!move_residual(context, residual))
	{
		shadow_move_context_invalidate(context);
		return FALSE;
	}

	UINT64* shown = context->shown;
	context->shown = context->wanted;
	context->wanted = shown;
	return TRUE;
}

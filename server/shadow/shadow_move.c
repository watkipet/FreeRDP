/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * Shadow server: moved blocks and changed tiles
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

/* A block moved in any direction is made of cells of this many pixels each way. It is looked for
 * from this many changed rows of a column on, and moved for this many changed cells. */
#define CELL 16u
#define MIN_DRAG_CHANGED 1024u
#define MIN_DRAG_CELLS 128u
#define MIN_BLOCK_CELLS 32u
#define MAX_BLOCKS 8u

/* Every SAMPLE-th row of the old picture is compared with SAMPLE rows of the new one in each
 * tile: whatever the distance, one of them is that row. */
#define SAMPLE 8u
#define MIN_VOTES 8u
#define VOTE_SLOTS 4096u
#define FILTER_BITS (1u << 19)
#define ROLL_BASE 0x5851F42D4C957F2Dull

#define CELL_CHANGED 1u
#define CELL_MATCHES 2u
#define CELL_MOVED 4u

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

typedef struct
{
	UINT64 hash;
	UINT32 x;
	UINT32 y; /* DUPLICATE_ROW: there more than once */
} MOVE_SEGMENT;

typedef struct
{
	INT32 dx;
	INT32 dy;
	UINT32 count;
} MOVE_VOTE;

struct shadow_move_context
{
	UINT32 width;
	UINT32 height;
	UINT32 columns;
	UINT32 tileRows;

	/* a column of 64 pixels after the other, height hashes each; 0: not known */
	UINT64* shown;
	UINT64* wanted;
	BOOL known; /* the client shows shown; if not, everything is damage */

	BYTE* tiles;      /* the damaged tiles */
	UINT32* votes;    /* 2 * height: for each distance, how many rows moved by it */
	MOVE_SLOT* slots; /* the rows of one column by their hash */
	UINT32 slotMask;
	MOVE_RUN* runs; /* for each column, up to maxRuns */
	UINT32* numRuns;
	UINT32 maxRuns;

	/* for blocks that moved in any direction */
	BYTE* picture; /* what the client shows, width * 4 bytes for a row */
	UINT32 cellColumns;
	UINT32 cellRows;
	BYTE* cells;
	UINT32* heights; /* of the matching cells above, for each column of cells */
	UINT32* stack;
	MOVE_SEGMENT* segments;
	UINT32 segmentMask;
	BYTE* filter;
	MOVE_VOTE* distances;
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
	free(context->picture);
	free(context->cells);
	free(context->heights);
	free(context->stack);
	free(context->segments);
	free(context->filter);
	free(context->distances);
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

	context->cellColumns = (width + CELL - 1) / CELL;
	context->cellRows = (height + CELL - 1) / CELL;
	UINT32 segments = 1;
	while (segments < context->columns * (height / SAMPLE + 1) * 2)
		segments *= 2;
	context->segmentMask = segments - 1;
	context->picture = calloc((size_t)width * height, BYTES_PER_PIXEL);
	context->cells = calloc((size_t)context->cellColumns * context->cellRows, sizeof(BYTE));
	context->heights = calloc((size_t)context->cellColumns + 1, sizeof(UINT32));
	context->stack = calloc((size_t)context->cellColumns + 1, sizeof(UINT32));
	context->segments = calloc(segments, sizeof(MOVE_SEGMENT));
	context->filter = calloc(FILTER_BITS / 8, sizeof(BYTE));
	context->distances = calloc(VOTE_SLOTS, sizeof(MOVE_VOTE));
	if (!context->picture || !context->cells || !context->heights || !context->stack ||
	    !context->segments || !context->filter || !context->distances)
	{
		shadow_move_context_free(context);
		return nullptr;
	}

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
	context->known = FALSE;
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
	memset(context->tiles, context->known ? 0 : 1, (size_t)context->columns * context->tileRows);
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

static UINT32 move_pixel(const BYTE* line, UINT32 x)
{
	UINT32 pixel = 0;
	memcpy(&pixel, &line[(size_t)x * BYTES_PER_PIXEL], sizeof(pixel));
	return pixel;
}

static UINT32 move_segment_index(UINT64 hash)
{
	return (UINT32)((hash * 0xD6E8FEB86659FD93ull) >> 32);
}

static MOVE_SEGMENT* move_segment(SHADOW_MOVE_CONTEXT* context, UINT64 hash)
{
	UINT32 index = move_segment_index(hash) & context->segmentMask;
	while ((context->segments[index].hash != 0) && (context->segments[index].hash != hash))
		index = (index + 1) & context->segmentMask;
	return &context->segments[index];
}

/* Segments of 64 pixels of the old picture that are there once */
static void move_index_segments(SHADOW_MOVE_CONTEXT* context)
{
	memset(context->segments, 0, sizeof(MOVE_SEGMENT) * ((size_t)context->segmentMask + 1));
	memset(context->filter, 0, FILTER_BITS / 8);

	for (UINT32 y = 0; y < context->height; y += SAMPLE)
	{
		const BYTE* line = &context->picture[(size_t)y * context->width * BYTES_PER_PIXEL];
		const BYTE* tiles = &context->tiles[(size_t)(y / TILE) * context->columns];
		for (UINT32 column = 0; (column + 1) * TILE <= context->width; column++)
		{
			if (!tiles[column])
				continue;
			UINT64 hash = 0;
			for (UINT32 x = column * TILE; x < (column + 1) * TILE; x++)
				hash = hash * ROLL_BASE + move_pixel(line, x) + 1;
			if (hash == 0)
				continue;

			MOVE_SEGMENT* segment = move_segment(context, hash);
			segment->y = (segment->hash == 0) ? y : DUPLICATE_ROW;
			segment->x = column * TILE;
			segment->hash = hash;
			const UINT32 bit = move_segment_index(hash) % FILTER_BITS;
			context->filter[bit / 8] |= (BYTE)(1u << (bit % 8));
		}
	}
}

static void move_vote(SHADOW_MOVE_CONTEXT* context, INT32 dx, INT32 dy)
{
	UINT32 index = ((UINT32)dx * 0x9E3779B1u) ^ ((UINT32)dy * 0x85EBCA77u);
	index ^= index >> 15;
	for (UINT32 probe = 0; probe < 16; probe++)
	{
		MOVE_VOTE* vote = &context->distances[(index + probe) % VOTE_SLOTS];
		if (vote->count == 0)
		{
			vote->dx = dx;
			vote->dy = dy;
		}
		if ((vote->dx == dx) && (vote->dy == dy))
		{
			vote->count++;
			return;
		}
	}
}

/* Look for the segments of the old picture at every place of the new one */
static void move_vote_line(SHADOW_MOVE_CONTEXT* context, const BYTE* line, UINT32 y, UINT32 left,
                           UINT32 right, UINT64 leaving)
{
	UINT64 hash = 0;
	for (UINT32 x = left; x < right; x++)
	{
		hash = hash * ROLL_BASE + move_pixel(line, x) + 1;
		if (x >= left + TILE)
			hash -= ((UINT64)move_pixel(line, x - TILE) + 1) * leaving;
		if ((x + 1 < left + TILE) || (hash == 0))
			continue;

		const UINT32 bit = move_segment_index(hash) % FILTER_BITS;
		if (!(context->filter[bit / 8] & (1u << (bit % 8))))
			continue;
		const MOVE_SEGMENT* segment = move_segment(context, hash);
		if ((segment->hash == 0) || (segment->y == DUPLICATE_ROW))
			continue;
		const INT32 dx = (INT32)(x + 1 - TILE) - (INT32)segment->x;
		const INT32 dy = (INT32)y - (INT32)segment->y;
		if ((dx != 0) || (dy != 0))
			move_vote(context, dx, dy);
	}
}

/* The distance most of what changed moved by */
static BOOL move_drag_distance(SHADOW_MOVE_CONTEXT* context, const BYTE* data, UINT32 step,
                               INT32* dx, INT32* dy)
{
	UINT64 leaving = 1; /* ROLL_BASE to the power of TILE: what a pixel counts when it leaves */
	for (UINT32 index = 0; index < TILE; index++)
		leaving *= ROLL_BASE;

	move_index_segments(context);
	memset(context->distances, 0, sizeof(MOVE_VOTE) * VOTE_SLOTS);

	for (UINT32 y = 0; y < context->height; y++)
	{
		if ((y % TILE) / SAMPLE != (TILE / SAMPLE) / 2)
			continue;
		const BYTE* line = &data[(size_t)y * step];
		const BYTE* tiles = &context->tiles[(size_t)(y / TILE) * context->columns];
		UINT32 column = 0;
		while (column < context->columns)
		{
			const UINT32 first = column;
			while ((column < context->columns) && tiles[column])
				column++;
			if (column > first)
				move_vote_line(context, line, y, first * TILE, MIN(column * TILE, context->width),
				               leaving);
			column++;
		}
	}

	const MOVE_VOTE* best = &context->distances[0];
	for (UINT32 index = 1; index < VOTE_SLOTS; index++)
	{
		if (context->distances[index].count > best->count)
			best = &context->distances[index];
	}
	*dx = best->dx;
	*dy = best->dy;
	return best->count >= MIN_VOTES;
}

static BOOL move_cell_equals(const SHADOW_MOVE_CONTEXT* context, const BYTE* data, UINT32 step,
                             UINT32 cx, UINT32 cy, INT32 dx, INT32 dy)
{
	const UINT32 left = cx * CELL;
	const UINT32 top = cy * CELL;
	const UINT32 width = MIN(CELL, context->width - left);
	const UINT32 height = MIN(CELL, context->height - top);
	const INT32 fromX = (INT32)left - dx;
	const INT32 fromY = (INT32)top - dy;
	if ((fromX < 0) || (fromY < 0) || ((UINT32)fromX + width > context->width) ||
	    ((UINT32)fromY + height > context->height))
		return FALSE;

	const size_t pictureStep = (size_t)context->width * BYTES_PER_PIXEL;
	const BYTE* now = &data[(size_t)top * step + (size_t)left * BYTES_PER_PIXEL];
	const BYTE* old =
	    &context->picture[(size_t)fromY * pictureStep + (size_t)fromX * BYTES_PER_PIXEL];
	for (UINT32 y = 0; y < height; y++)
	{
		if (memcmp(&now[(size_t)y * step], &old[y * pictureStep],
		           (size_t)width * BYTES_PER_PIXEL) != 0)
			return FALSE;
	}
	return TRUE;
}

static void move_compare_cells(SHADOW_MOVE_CONTEXT* context, const BYTE* data, UINT32 step,
                               INT32 dx, INT32 dy)
{
	for (UINT32 cy = 0; cy < context->cellRows; cy++)
	{
		const BYTE* tiles = &context->tiles[(size_t)(cy * CELL / TILE) * context->columns];
		for (UINT32 cx = 0; cx < context->cellColumns; cx++)
		{
			BYTE* cell = &context->cells[(size_t)cy * context->cellColumns + cx];
			*cell = 0;
			if (!tiles[cx * CELL / TILE])
				continue;
			if (!move_cell_equals(context, data, step, cx, cy, 0, 0))
				*cell |= CELL_CHANGED;
			if (move_cell_equals(context, data, step, cx, cy, dx, dy))
				*cell |= CELL_MATCHES;
		}
	}
}

/* The largest rectangle of cells that match and are in no block yet. Returns its size. */
static UINT32 move_largest_block(SHADOW_MOVE_CONTEXT* context, RECTANGLE_16* block)
{
	const UINT32 columns = context->cellColumns;
	UINT32 best = 0;
	memset(context->heights, 0, sizeof(UINT32) * ((size_t)columns + 1));

	for (UINT32 cy = 0; cy < context->cellRows; cy++)
	{
		const BYTE* cells = &context->cells[(size_t)cy * columns];
		UINT32 depth = 0;
		/* one more column, of height 0, ends every rectangle of the row */
		for (UINT32 cx = 0; cx <= columns; cx++)
		{
			if (cx < columns)
				context->heights[cx] = ((cells[cx] & (CELL_MATCHES | CELL_MOVED)) == CELL_MATCHES)
				                           ? context->heights[cx] + 1
				                           : 0;
			while ((depth > 0) &&
			       (context->heights[context->stack[depth - 1]] >= context->heights[cx]))
			{
				const UINT32 rows = context->heights[context->stack[--depth]];
				const UINT32 left = (depth > 0) ? context->stack[depth - 1] + 1 : 0;
				if (rows * (cx - left) > best)
				{
					best = rows * (cx - left);
					block->left = WINPR_ASSERTING_INT_CAST(UINT16, left);
					block->right = WINPR_ASSERTING_INT_CAST(UINT16, cx);
					block->top = WINPR_ASSERTING_INT_CAST(UINT16, cy + 1 - rows);
					block->bottom = WINPR_ASSERTING_INT_CAST(UINT16, cy + 1);
				}
			}
			context->stack[depth++] = cx;
		}
	}
	return best;
}

static BOOL move_overlaps(const RECTANGLE_16* a, const RECTANGLE_16* b)
{
	return (a->left < b->right) && (b->left < a->right) && (a->top < b->bottom) &&
	       (b->top < a->bottom);
}

/* An order in which no move writes what a later one reads: rectangles that all go the same way
 * always have one, from the foremost to the last */
static void move_order(SHADOW_MOVE* moves, UINT32 count)
{
	for (UINT32 done = 0; done < count; done++)
	{
		UINT32 next = done;
		for (UINT32 index = done; index < count; index++)
		{
			BOOL free = TRUE;
			for (UINT32 other = done; free && (other < count); other++)
				free = (other == index) || !move_overlaps(&moves[index].dest, &moves[other].src);
			if (free)
			{
				next = index;
				break;
			}
		}
		const SHADOW_MOVE move = moves[next];
		moves[next] = moves[done];
		moves[done] = move;
	}
}

/* Blocks, as of a window that was dragged, that the client has somewhere else. Returns how many
 * changed cells they make right. */
static UINT32 move_find_blocks(SHADOW_MOVE_CONTEXT* context, const BYTE* data, UINT32 step,
                               SHADOW_MOVE* moves, UINT32* count)
{
	INT32 dx = 0;
	INT32 dy = 0;
	*count = 0;
	if (!move_drag_distance(context, data, step, &dx, &dy))
		return 0;
	move_compare_cells(context, data, step, dx, dy);

	UINT32 gain = 0;
	while (*count < MAX_BLOCKS)
	{
		RECTANGLE_16 block = WINPR_C_ARRAY_INIT;
		if (move_largest_block(context, &block) < MIN_BLOCK_CELLS)
			break;

		for (UINT32 cy = block.top; cy < block.bottom; cy++)
		{
			for (UINT32 cx = block.left; cx < block.right; cx++)
			{
				BYTE* cell = &context->cells[(size_t)cy * context->cellColumns + cx];
				gain += (*cell & CELL_CHANGED) ? 1 : 0;
				*cell |= CELL_MOVED;
			}
		}

		SHADOW_MOVE* move = &moves[(*count)++];
		move->dest.left = WINPR_ASSERTING_INT_CAST(UINT16, block.left * CELL);
		move->dest.top = WINPR_ASSERTING_INT_CAST(UINT16, block.top * CELL);
		move->dest.right =
		    WINPR_ASSERTING_INT_CAST(UINT16, MIN(block.right * CELL, context->width));
		move->dest.bottom =
		    WINPR_ASSERTING_INT_CAST(UINT16, MIN(block.bottom * CELL, context->height));
		move->src.left = WINPR_ASSERTING_INT_CAST(UINT16, (INT32)move->dest.left - dx);
		move->src.top = WINPR_ASSERTING_INT_CAST(UINT16, (INT32)move->dest.top - dy);
		move->src.right = WINPR_ASSERTING_INT_CAST(UINT16, (INT32)move->dest.right - dx);
		move->src.bottom = WINPR_ASSERTING_INT_CAST(UINT16, (INT32)move->dest.bottom - dy);
	}
	move_order(moves, *count);
	return gain;
}

/* The client moved the blocks: tiles without another changed cell are right */
static void move_apply_blocks(SHADOW_MOVE_CONTEXT* context)
{
	for (UINT32 ty = 0; ty < context->tileRows; ty++)
	{
		for (UINT32 tx = 0; tx < context->columns; tx++)
		{
			if (!context->tiles[(size_t)ty * context->columns + tx])
				continue;
			BOOL right = TRUE;
			const UINT32 endY = MIN((ty + 1) * TILE / CELL, context->cellRows);
			const UINT32 endX = MIN((tx + 1) * TILE / CELL, context->cellColumns);
			for (UINT32 cy = ty * TILE / CELL; right && (cy < endY); cy++)
			{
				for (UINT32 cx = tx * TILE / CELL; right && (cx < endX); cx++)
				{
					const BYTE cell = context->cells[(size_t)cy * context->cellColumns + cx];
					right = (cell & (CELL_CHANGED | CELL_MOVED)) != CELL_CHANGED;
				}
			}
			if (right)
			{
				const size_t first = (size_t)tx * context->height + (size_t)ty * TILE;
				memcpy(&context->shown[first], &context->wanted[first],
				       MIN(TILE, context->height - ty * TILE) * sizeof(UINT64));
			}
		}
	}
}

/* Only the damaged tiles that did change matter from here on */
static void move_keep_changed_tiles(SHADOW_MOVE_CONTEXT* context)
{
	for (UINT32 ty = 0; ty < context->tileRows; ty++)
	{
		for (UINT32 tx = 0; tx < context->columns; tx++)
		{
			BYTE* tile = &context->tiles[(size_t)ty * context->columns + tx];
			if (*tile && !move_tile_differs(context, tx, ty))
				*tile = 0;
		}
	}
}

static void move_copy_tiles(SHADOW_MOVE_CONTEXT* context, const BYTE* data, UINT32 step)
{
	const size_t pictureStep = (size_t)context->width * BYTES_PER_PIXEL;
	for (UINT32 y = 0; y < context->height; y++)
	{
		const BYTE* tiles = &context->tiles[(size_t)(y / TILE) * context->columns];
		for (UINT32 tx = 0; tx < context->columns; tx++)
		{
			if (!tiles[tx])
				continue;
			const size_t left = (size_t)tx * TILE;
			memcpy(&context->picture[y * pictureStep + left * BYTES_PER_PIXEL],
			       &data[(size_t)y * step + left * BYTES_PER_PIXEL],
			       MIN(TILE, context->width - left) * BYTES_PER_PIXEL);
		}
	}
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

	move_keep_changed_tiles(context);
	if (context->known && (changed >= MIN_CHANGED))
	{
		UINT32 count = 0;
		UINT32 gain = 0;
		const INT32 distance = move_distance(context);
		if (distance != 0)
		{
			move_find_runs(context, distance);
			count = move_collect(context, distance, moves);
			gain = move_gain(context, moves, count);
		}

		SHADOW_MOVE blocks[MAX_BLOCKS] = WINPR_C_ARRAY_INIT;
		UINT32 numBlocks = 0;
		UINT32 cells = 0;
		if ((changed >= MIN_DRAG_CHANGED) && (gain < changed / 2))
			cells = move_find_blocks(context, data, step, blocks, &numBlocks);

		if ((cells >= MIN_DRAG_CELLS) && (cells * CELL * CELL > gain * TILE))
		{
			move_apply_blocks(context);
			memcpy(moves, blocks, numBlocks * sizeof(SHADOW_MOVE));
			*numMoves = numBlocks;
		}
		else if (gain >= MIN_GAIN)
		{
			move_apply(context, moves, count);
			*numMoves = count;
		}
	}
	move_copy_tiles(context, data, step);

	if (!move_residual(context, residual))
	{
		shadow_move_context_invalidate(context);
		return FALSE;
	}

	UINT64* shown = context->shown;
	context->shown = context->wanted;
	context->wanted = shown;
	context->known = TRUE;
	return TRUE;
}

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

#ifndef FREERDP_SERVER_SHADOW_MOVE_H
#define FREERDP_SERVER_SHADOW_MOVE_H

#include <winpr/wtypes.h>

#include <freerdp/types.h>
#include <freerdp/codec/region.h>

#ifdef __cplusplus
extern "C"
{
#endif

	/* What a client shows: a hash for each row of 64 pixels, to find what it has already, in place
	 * or scrolled up or down, and the picture, to find what moved in any direction. */
	typedef struct shadow_move_context SHADOW_MOVE_CONTEXT;

	/* The client copies src to dest, of the same size, within its surface */
	typedef struct
	{
		RECTANGLE_16 src;
		RECTANGLE_16 dest;
	} SHADOW_MOVE;

#define SHADOW_MOVE_MAX 64

	void shadow_move_context_free(SHADOW_MOVE_CONTEXT* context);

	/* A client of which nothing is known: the first plan sends everything, whatever the damage */
	WINPR_ATTR_MALLOC(shadow_move_context_free, 1)
	WINPR_ATTR_NODISCARD
	SHADOW_MOVE_CONTEXT* shadow_move_context_new(UINT32 width, UINT32 height);

	WINPR_ATTR_NODISCARD
	BOOL shadow_move_context_matches(const SHADOW_MOVE_CONTEXT* context, UINT32 width,
	                                 UINT32 height);

	/* Forget what the client shows: the next plan sends everything, whatever the damage */
	void shadow_move_context_invalidate(SHADOW_MOVE_CONTEXT* context);

	/* How to bring the client up to date, when only damage changed since the last call: the moves,
	 * in their order, and then the tiles of 64x64 pixels in residual (initialized by the caller)
	 * with their new content. The client is taken to have done it. data has 4 bytes for a pixel.
	 * Returns FALSE when out of memory; the context is invalidated then. */
	WINPR_ATTR_NODISCARD
	BOOL shadow_move_plan(SHADOW_MOVE_CONTEXT* context, const BYTE* data, UINT32 step,
	                      const REGION16* damage, SHADOW_MOVE moves[SHADOW_MOVE_MAX],
	                      UINT32* numMoves, REGION16* residual);

#ifdef __cplusplus
}
#endif

#endif /* FREERDP_SERVER_SHADOW_MOVE_H */

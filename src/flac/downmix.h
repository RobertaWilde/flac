/* flac - Command-line FLAC encoder/decoder
 * Copyright (C) 2026  Xiph.Org Foundation
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program; if not, write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
 */

#ifndef FLAC__DOWNMIX_H
#define FLAC__DOWNMIX_H

#include "FLAC/ordinals.h"

#define FLAC__DOWNMIX_MAX_CHANNELS 8

/*
 * Loudness-preserving multichannel -> stereo downmix.
 *
 * The plan is the "layout / weight / gain / target-loudness" table.
 * It is fully computed (including matrix validation and the
 * loudness-compensation gain) before any sample is downmixed.
 */
typedef struct {
	char layout_name[32];        /* channel layout, e.g. "5.1 (side)" */
	uint32_t channels;           /* number of input channels */
	FLAC__uint32 channel_mask;   /* WAV/SMPTE channel mask, 0 = unknown */
	double weight[FLAC__DOWNMIX_MAX_CHANNELS];      /* per-channel loudness weight */
	double matrix[2][FLAC__DOWNMIX_MAX_CHANNELS];   /* downmix matrix [L/R][in] */
	double gain;                 /* loudness compensation gain (computed) */
	double target_loudness;      /* target loudness ratio, 1.0 = preserve */
	FLAC__bool used_fallback_layout;  /* layout unknown, generic matrix used */
	FLAC__bool used_fallback_weights; /* all-zero weights replaced by equal ones */
} flac__downmix_plan_t;

/*
 * Build the downmix plan for the given input layout.  Selects the
 * layout entry, copies weights and matrix, validates the matrix and
 * computes the compensation gain.  Returns false (and fills 'error')
 * only for unrecoverable problems; known edge cases (unknown layout,
 * all-zero weights) are handled with fallbacks and flagged in the plan.
 */
FLAC__bool flac__downmix_plan_init(flac__downmix_plan_t *plan, uint32_t channels, FLAC__uint32 channel_mask, double target_loudness, char *error, size_t error_size);

/*
 * Validate a downmix matrix: all coefficients finite and bounded,
 * each output row has at least one non-zero coefficient, the weight
 * sum is positive and the compensation gain is finite and positive.
 */
FLAC__bool flac__downmix_validate_matrix(const flac__downmix_plan_t *plan, char *error, size_t error_size);

/*
 * Downmix one block of planar input to interleaved-free stereo output.
 * 'input' must have plan->channels pointers to 'samples' samples each.
 */
void flac__downmix_to_stereo(const flac__downmix_plan_t *plan, const FLAC__int32 * const input[], FLAC__int32 *left, FLAC__int32 *right, uint32_t samples);

#endif

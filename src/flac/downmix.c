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

#ifdef HAVE_CONFIG_H
#  include <config.h>
#endif

#include <math.h>
#include <stdio.h>
#include <string.h>
#include "FLAC/ordinals.h"
#include "downmix.h"

/* 1/sqrt(2), standard -3dB center/surround downmix coefficient */
#define DOWNMIX_SQRT1_2 0.70710678118654752440

/* WAV/SMPTE channel mask bits */
#define MASK_FL  0x0001
#define MASK_FR  0x0002
#define MASK_FC  0x0004
#define MASK_LFE 0x0008
#define MASK_BL  0x0010
#define MASK_BR  0x0020
#define MASK_FLC 0x0040
#define MASK_FRC 0x0080
#define MASK_BC  0x0100
#define MASK_SL  0x0200
#define MASK_SR  0x0400

/*
 * Channel layout table.  Channel order follows the FLAC/SMPTE
 * assignment (same order the decoder hands us the channels in).
 * Columns: layout name, channel mask, channel count, per-channel
 * loudness weights, base downmix matrix [L/R][channel].
 * The compensation gain is computed from these before downmixing.
 */
typedef struct {
	const char *name;
	FLAC__uint32 channel_mask;
	uint32_t channels;
	double weight[FLAC__DOWNMIX_MAX_CHANNELS];
	double matrix[2][FLAC__DOWNMIX_MAX_CHANNELS];
} downmix_layout_t;

static const downmix_layout_t layout_table[] = {
	/* name            mask    ch  weights                            L row                              R row */
	{ "mono",     MASK_FC,                 1, { 1,0,0,0,0,0,0,0 }, { { 1,0,0,0,0,0,0,0 },                     { 1,0,0,0,0,0,0,0 } } },
	{ "stereo",   MASK_FL|MASK_FR,         2, { 1,1,0,0,0,0,0,0 }, { { 1,0,0,0,0,0,0,0 },                     { 0,1,0,0,0,0,0,0 } } },
	{ "3.0",      MASK_FL|MASK_FR|MASK_FC, 3, { 1,1,1,0,0,0,0,0 }, { { 1,0,DOWNMIX_SQRT1_2,0,0,0,0,0 },       { 0,1,DOWNMIX_SQRT1_2,0,0,0,0,0 } } },
	{ "4.0",      0x0033,                  4, { 1,1,1,1,0,0,0,0 }, { { 1,0,DOWNMIX_SQRT1_2,0,0,0,0,0 },       { 0,1,0,DOWNMIX_SQRT1_2,0,0,0,0 } } },
	{ "5.0",      0x0607,                  5, { 1,1,1,1,1,0,0,0 }, { { 1,0,DOWNMIX_SQRT1_2,DOWNMIX_SQRT1_2,0,0,0,0 }, { 0,1,DOWNMIX_SQRT1_2,0,DOWNMIX_SQRT1_2,0,0,0 } } },
	{ "5.1",      0x060f,                  6, { 1,1,1,0,1,1,0,0 }, { { 1,0,DOWNMIX_SQRT1_2,0,DOWNMIX_SQRT1_2,0,0,0 }, { 0,1,DOWNMIX_SQRT1_2,0,0,DOWNMIX_SQRT1_2,0,0 } } },
	{ "6.1",      0x070f,                  7, { 1,1,1,0,1,1,1,0 }, { { 1,0,DOWNMIX_SQRT1_2,0,DOWNMIX_SQRT1_2,0,DOWNMIX_SQRT1_2,0 }, { 0,1,DOWNMIX_SQRT1_2,0,0,DOWNMIX_SQRT1_2,DOWNMIX_SQRT1_2,0 } } },
	{ "7.1",      0x063f,                  8, { 1,1,1,0,1,1,1,1 }, { { 1,0,DOWNMIX_SQRT1_2,0,DOWNMIX_SQRT1_2,0,DOWNMIX_SQRT1_2,0 }, { 0,1,DOWNMIX_SQRT1_2,0,0,DOWNMIX_SQRT1_2,0,DOWNMIX_SQRT1_2 } } }
};

/* per-speaker defaults used to derive a matrix for masks that are not
 * in the table (e.g. a 5.1 stream with the center channel missing) */
typedef struct {
	FLAC__uint32 bit;
	double left, right, weight;
} speaker_default_t;

static const speaker_default_t speaker_defaults[] = {
	{ MASK_FL,  1.0,               0.0,               1.0 },
	{ MASK_FR,  0.0,               1.0,               1.0 },
	{ MASK_FC,  DOWNMIX_SQRT1_2,   DOWNMIX_SQRT1_2,   1.0 },
	{ MASK_LFE, 0.0,               0.0,               0.0 },
	{ MASK_BL,  DOWNMIX_SQRT1_2,   0.0,               1.0 },
	{ MASK_BR,  0.0,               DOWNMIX_SQRT1_2,   1.0 },
	{ MASK_FLC, DOWNMIX_SQRT1_2,   0.0,               1.0 },
	{ MASK_FRC, 0.0,               DOWNMIX_SQRT1_2,   1.0 },
	{ MASK_BC,  DOWNMIX_SQRT1_2,   DOWNMIX_SQRT1_2,   1.0 },
	{ MASK_SL,  DOWNMIX_SQRT1_2,   0.0,               1.0 },
	{ MASK_SR,  0.0,               DOWNMIX_SQRT1_2,   1.0 }
};

static uint32_t count_mask_bits(FLAC__uint32 mask)
{
	uint32_t n = 0;
	while(mask) {
		n += mask & 1;
		mask >>= 1;
	}
	return n;
}

static const downmix_layout_t *find_layout(uint32_t channels, FLAC__uint32 channel_mask)
{
	size_t i;
	for(i = 0; i < sizeof(layout_table)/sizeof(layout_table[0]); i++)
		if(layout_table[i].channels == channels && layout_table[i].channel_mask == channel_mask)
			return &layout_table[i];
	return 0;
}

static double weight_sum(const flac__downmix_plan_t *plan)
{
	double sum = 0.0;
	uint32_t ch;
	for(ch = 0; ch < plan->channels; ch++)
		sum += plan->weight[ch];
	return sum;
}

FLAC__bool flac__downmix_validate_matrix(const flac__downmix_plan_t *plan, char *error, size_t error_size)
{
	uint32_t ch;
	FLAC__bool left_has_coeff = false, right_has_coeff = false;

	if(plan->channels == 0 || plan->channels > FLAC__DOWNMIX_MAX_CHANNELS) {
		snprintf(error, error_size, "channel count %u out of range (1-%u)", plan->channels, (uint32_t)FLAC__DOWNMIX_MAX_CHANNELS);
		return false;
	}
	for(ch = 0; ch < plan->channels; ch++) {
		const double l = plan->matrix[0][ch], r = plan->matrix[1][ch];
		if(!isfinite(l) || !isfinite(r)) {
			snprintf(error, error_size, "matrix coefficient for channel %u is not finite", ch);
			return false;
		}
		if(fabs(l) > 8.0 || fabs(r) > 8.0) {
			snprintf(error, error_size, "matrix coefficient for channel %u out of safe range", ch);
			return false;
		}
		if(l != 0.0)
			left_has_coeff = true;
		if(r != 0.0)
			right_has_coeff = true;
	}
	if(!left_has_coeff || !right_has_coeff) {
		snprintf(error, error_size, "matrix has an all-zero %s output row", left_has_coeff? "right" : "left");
		return false;
	}
	if(weight_sum(plan) <= 0.0) {
		snprintf(error, error_size, "sum of channel weights is not positive");
		return false;
	}
	if(!isfinite(plan->gain) || plan->gain <= 0.0 || plan->gain > 64.0) {
		snprintf(error, error_size, "compensation gain is not finite and positive");
		return false;
	}
	return true;
}

FLAC__bool flac__downmix_plan_init(flac__downmix_plan_t *plan, uint32_t channels, FLAC__uint32 channel_mask, double target_loudness, char *error, size_t error_size)
{
	const downmix_layout_t *layout;
	uint32_t ch;
	double weighted_out_energy = 0.0, wsum;

	memset(plan, 0, sizeof(*plan));

	if(channels == 0 || channels > FLAC__DOWNMIX_MAX_CHANNELS) {
		snprintf(error, error_size, "channel count %u out of range (1-%u)", channels, (uint32_t)FLAC__DOWNMIX_MAX_CHANNELS);
		return false;
	}
	if(!(target_loudness > 0.0) || !isfinite(target_loudness)) {
		snprintf(error, error_size, "invalid target loudness");
		return false;
	}

	plan->channels = channels;
	plan->channel_mask = channel_mask;
	plan->target_loudness = target_loudness;

	layout = find_layout(channels, channel_mask);
	if(layout) {
		snprintf(plan->layout_name, sizeof(plan->layout_name), "%s", layout->name);
		memcpy(plan->weight, layout->weight, sizeof(plan->weight));
		memcpy(plan->matrix, layout->matrix, sizeof(plan->matrix));
	}
	else if(channel_mask != 0 && count_mask_bits(channel_mask) == channels) {
		/* derive a matrix from the individual speaker positions; this
		 * covers layouts with e.g. a missing center channel */
		size_t s;
		ch = 0;
		snprintf(plan->layout_name, sizeof(plan->layout_name), "custom (mask 0x%04x)", channel_mask);
		for(s = 0; s < sizeof(speaker_defaults)/sizeof(speaker_defaults[0]); s++) {
			if(channel_mask & speaker_defaults[s].bit) {
				plan->matrix[0][ch] = speaker_defaults[s].left;
				plan->matrix[1][ch] = speaker_defaults[s].right;
				plan->weight[ch] = speaker_defaults[s].weight;
				ch++;
			}
		}
	}
	else {
		/* unknown layout: route channel 0 to L, channel 1 to R and
		 * split any remaining channels evenly between both */
		snprintf(plan->layout_name, sizeof(plan->layout_name), "unknown");
		plan->used_fallback_layout = true;
		for(ch = 0; ch < channels; ch++) {
			plan->weight[ch] = 1.0;
			if(ch == 0)
				plan->matrix[0][ch] = 1.0;
			else if(ch == 1)
				plan->matrix[1][ch] = 1.0;
			else
				plan->matrix[0][ch] = plan->matrix[1][ch] = 0.5;
		}
		if(channels == 1)
			plan->matrix[1][0] = 1.0;
	}

	/* edge case: all-zero weights would make loudness compensation
	 * undefined; fall back to equal weights */
	if(weight_sum(plan) <= 0.0) {
		for(ch = 0; ch < channels; ch++)
			plan->weight[ch] = 1.0;
		plan->used_fallback_weights = true;
	}

	/* loudness compensation: assuming uncorrelated equal-power channels,
	 * input loudness ~ sum(weight), output loudness ~
	 * gain^2 * sum(weight * (mL^2 + mR^2)); solve for the gain that
	 * makes output loudness equal target_loudness * input loudness */
	wsum = weight_sum(plan);
	for(ch = 0; ch < channels; ch++)
		weighted_out_energy += plan->weight[ch] * (plan->matrix[0][ch]*plan->matrix[0][ch] + plan->matrix[1][ch]*plan->matrix[1][ch]);
	if(weighted_out_energy <= 0.0) {
		/* edge case: the matrix routes all channels nowhere (e.g. an
		 * LFE-only stream); fall back to the generic matrix */
		plan->used_fallback_layout = true;
		memset(plan->matrix, 0, sizeof(plan->matrix));
		for(ch = 0; ch < channels; ch++) {
			if(ch == 0)
				plan->matrix[0][ch] = 1.0;
			else if(ch == 1)
				plan->matrix[1][ch] = 1.0;
			else
				plan->matrix[0][ch] = plan->matrix[1][ch] = 0.5;
		}
		if(channels == 1)
			plan->matrix[1][0] = 1.0;
		weighted_out_energy = 0.0;
		for(ch = 0; ch < channels; ch++)
			weighted_out_energy += plan->weight[ch] * (plan->matrix[0][ch]*plan->matrix[0][ch] + plan->matrix[1][ch]*plan->matrix[1][ch]);
		if(weighted_out_energy <= 0.0) {
			snprintf(error, error_size, "downmix matrix produces no output energy");
			return false;
		}
	}
	plan->gain = sqrt(target_loudness * wsum / weighted_out_energy);

	if(!flac__downmix_validate_matrix(plan, error, error_size))
		return false;

	return true;
}

void flac__downmix_to_stereo(const flac__downmix_plan_t *plan, const FLAC__int32 * const input[], FLAC__int32 *left, FLAC__int32 *right, uint32_t samples)
{
	const uint32_t channels = plan->channels;
	double coeff_l[FLAC__DOWNMIX_MAX_CHANNELS], coeff_r[FLAC__DOWNMIX_MAX_CHANNELS];
	uint32_t ch;
	uint32_t i;

	for(ch = 0; ch < channels; ch++) {
		coeff_l[ch] = plan->matrix[0][ch] * plan->gain;
		coeff_r[ch] = plan->matrix[1][ch] * plan->gain;
	}

	for(i = 0; i < samples; i++) {
		double l = 0.0, r = 0.0;
		for(ch = 0; ch < channels; ch++) {
			const double s = (double)input[ch][i];
			l += coeff_l[ch] * s;
			r += coeff_r[ch] * s;
		}
		if(l > 2147483647.0) l = 2147483647.0;
		else if(l < -2147483648.0) l = -2147483648.0;
		if(r > 2147483647.0) r = 2147483647.0;
		else if(r < -2147483648.0) r = -2147483648.0;
		left[i] = (FLAC__int32)floor(l + 0.5);
		right[i] = (FLAC__int32)floor(r + 0.5);
	}
}

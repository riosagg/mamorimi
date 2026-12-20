/* SPDX-License-Identifier: AGPL-3.0-only
 * Additional permission under AGPL v3 section 7: see LICENSE-EXCEPTION.
 */
#pragma once

// Extra fields (including the leading comma) for the USB perf JSON object.
// Called only by the console task. The first sample establishes the baseline.
#define DEV_METRICS_JSON_SIZE 128
void dev_metrics_json(char out[DEV_METRICS_JSON_SIZE]);

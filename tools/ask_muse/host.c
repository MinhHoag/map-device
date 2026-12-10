// Host equivalents of the microphone model front end and the device CTC readout.
#include "citrinet_tables.h"
#include "mmrt.h"
#include "stt_core.h"
#include <stdlib.h>
#include <string.h>

static int run_clip(const void *image, size_t bytes, const int16_t *pcm, int samples,
                    int16_t *logits, size_t capacity, int *exponent, char *text, size_t text_size)
{
    mmrt_model_t model = {0};
    if (samples <= 0 || mmrt_open(&model, image, bytes)) return -1;
    int frames = stt_num_frames(samples);
    size_t count = (size_t)frames * MEL_N;
    float *features = calloc(count, sizeof(float));
    float *scratch = calloc(stt_scratch_floats(), sizeof(float));
    int16_t *q16 = calloc(count, sizeof(int16_t));
    int8_t *q8 = calloc(count, sizeof(int8_t));
    int16_t *wide = NULL;
    int result = -1;
    if (!features || !scratch || !q16 || !q8) goto done;
    stt_features(pcm, samples, features, scratch);
    stt_fill_quant(features, frames, q16, frames, model.tensors[model.hdr->input].exp);
    for (size_t i = 0; i < count; i++)
        q8[i] = q16[i] > 127 ? 127 : (q16[i] < -128 ? -128 : q16[i]);
    int steps = 0;
    const int8_t *raw = mmrt_run(&model, q8, frames, &steps, malloc, free);
    const int classes = VOCAB_N + 1;
    if (!raw || model.hdr->out_valid != classes || steps <= 0) goto done;
    if (logits && (size_t)steps * classes > capacity) goto done;
    int stride = model.tensors[model.hdr->output].channels;
    wide = logits ? logits : calloc((size_t)steps * classes, sizeof(int16_t));
    if (!wide) goto done;
    for (int t = 0; t < steps; t++)
        for (int v = 0; v < classes; v++) wide[t*classes+v] = raw[t*stride+v];
    if (exponent) *exponent = model.tensors[model.hdr->output].exp;
    result = text ? stt_ctc_greedy(wide, steps, VOCAB_N, VOCAB, text, text_size) : steps;
done:
    if (wide != logits) free(wide);
    free(q8); free(q16); free(scratch); free(features);
    mmrt_close(&model, free);
    return result;
}

int extract_logits(const void *image, size_t bytes, const int16_t *pcm, int samples,
                   int16_t *out, size_t capacity, int *exponent)
{
    return run_clip(image, bytes, pcm, samples, out, capacity, exponent, NULL, 0);
}

int transcribe(const void *image, size_t bytes, const int16_t *pcm, int samples,
               char *text, size_t capacity)
{
    return run_clip(image, bytes, pcm, samples, NULL, 0, NULL, text, capacity);
}

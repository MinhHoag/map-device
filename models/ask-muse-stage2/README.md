# Ask Muse stage 2 speech model

`ask_muse_stage2_int4.mmrt` is a drop-in replacement for the model-v1 release
(`smartnote_stt_int4.mmrt`). It has the same 5,991,488-byte size and layout. Only the final output projection
weights are retrained on Minh's XIAO recordings with replay toward the original model.

SHA-256: `6e8aad26b1e11ef2bbef2c3d816a83b192de413a78e64f2cfadedb4236c13b97`

Flash it to the model partition the same way as model-v1:

```
python -m esptool --chip esp32s3 --port COM3 write-flash 0x190000 models/ask-muse-stage2/ask_muse_stage2_int4.mmrt
```

## Accuracy

Decoded through the firmware speech engine built for Windows. The night test is 50 XIAO clips that were never used
for training or for picking the model.

| | Original model-v1 | Stage 2 |
|---|---|---|
| Ask Muse routed, night test | 0/20 | 14/20 |
| Word error rate, night test | 65.6% | 49.0% |
| Wh words recognised, night test | 14/31 | 18/31 |
| False Ask Muse actions, all sets | 0 | 0 |
| Word error rate, 1,567-clip corpus | 12.4% | 9.3% |
| Word error rate, 833 corpus clips never trained on | 12.6% | 11.0% |

The request text after "ask muse" still has at least one wrong word on every night test clip, so Muse receives
the right request with some misheard words. Noise robustness is untested.

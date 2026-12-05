# MAP speech model v1

Artifact: smartnote_stt_int4.mmrt
Size: 5991488 bytes
SHA-256: 87afbdff99d9567434a993c93c465d58c267a49fcd7508085b4333dae7152b77

Derived from NVIDIA's stt_en_citrinet_256_ls (English Citrinet-256, LibriSpeech), licensed CC BY 4.0:
https://huggingface.co/nvidia/stt_en_citrinet_256_ls
https://creativecommons.org/licenses/by/4.0/

Changes: locally fine-tuned for SmartNote/MAP recordings and command examples, converted to MMRT and quantized to 4-bit codebooks with BabyTalk exporter tools by Thomas Lackner:
https://github.com/tlack/babytalk
https://github.com/tlack/babytalk/blob/main/models/README.md

This file exactly matches the legacy models/babytalk_ho/export/mmrt/citrinet256_int4.mmrt export and the presentation/model copy. The associated local training checkpoint is citrinet_ls_ho.nemo. No new training or quantization was performed for this release.

Model weights retain NVIDIA attribution and CC BY 4.0 terms; they are not covered by BabyTalk's MIT code license. No endorsement is implied. No warranty or claim of unseen-speaker accuracy is made. Raw personal recordings are not included.

Target: MAP standalone epaper154_stt, XIAO ESP32-S3 Sense with 8 MiB flash and PSRAM. The model partition starts at 0x190000 and has size 0x600000. Install firmware with the matching partition table first; close the serial monitor before flashing.

python -m esptool --chip esp32s3 --port COM3 write-flash 0x190000 smartnote_stt_int4.mmrt

Replace COM3 with your actual board port. This command is specific to MAP's partition layout. Do not use upstream BabyTalk or old SmartNote offsets. Do not erase all flash when retaining other data. Normal MAP firmware uploads preserve the model partition.

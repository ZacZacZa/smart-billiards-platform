#!/bin/bash
# fetch_models.sh — download the optional Tier-2 TFLite model for the AI Box
#
# The AI Box works fully offline with its built-in Tier-1 recognition (teach
# objects by holding them up). This OPTIONAL download adds the general
# MobileNet imagenet classifier on top (Stage 2 concept): the box detects the
# file at boot and reports it as tier2 "present(stub)" in telemetry; inference
# glue is future work, nothing breaks without it.
#
# Usage:
#   scripts/fetch_models.sh                          # → ./models_out/
#   scripts/fetch_models.sh /Volumes/CAMBOX/models   # straight onto the SD card
#
# Then copy mobilenet_v1_int8.tflite + labels.txt onto the SD card's /models/.

set -euo pipefail

out="${1:-./models_out}"
mkdir -p "$out"
tmp="$(mktemp -t fetchmodels).zip"

echo "Downloading MobileNet v1 (int8, imagenet)..."
curl -fsSL "https://storage.googleapis.com/download.tensorflow.org/models/tflite/mobilenet_v1_1.0_224_quant_and_labels.zip" -o "$tmp"

unzip -o "$tmp" -d "$out" >/dev/null
rm -f "$tmp"
rm -rf "$out/__MACOSX"

# normalize names to what the firmware looks for
mv -f "$out/mobilenet_v1_1.0_224_quant.tflite" "$out/mobilenet_v1_int8.tflite" 2>/dev/null || true
mv -f "$out/labels_mobilenet_quant_v1_224.txt" "$out/labels.txt" 2>/dev/null || true

echo "Done → $out"
ls -la "$out"
echo
echo "Copy mobilenet_v1_int8.tflite and labels.txt to the SD card's /models/ folder."

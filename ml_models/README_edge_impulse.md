# ML Models — Setup Guide

This folder is where you place trained model files. The `.tflite` files are NOT included in the repo — they are either downloaded from public sources or trained by you using the free services below.

---

## Expected files

| Filename | Size | Purpose | Source |
|---|---|---|---|
| `mobilenet_v1_int8.tflite` | ~0.5–4.3 MB | General 1000-class ImageNet classifier | TFLite Model Zoo |
| `billiards_ei.tflite` | ~100–500 KB | Custom billiards ball classifier (1-15, cue, none) | Edge Impulse (you train this) |
| `digits_int8.tflite` | ~100 KB | MNIST-style digit recognizer (0–9) | TFLite Model Zoo / ESP-DL |

Place any `.tflite` file here, then copy it to your SD card at `/models/<filename>`.

---

## Option A — Download a pre-trained MobileNetV1 (no training needed)

1. Go to: [www.tensorflow.org/lite/models/image_classification](https://www.tensorflow.org/lite/models/image_classification/overview)
2. Download one of:
   - `mobilenet_v1_1.0_224_quant.tflite` (4.3 MB, 1000 classes, most accurate)
   - `mobilenet_v1_0.25_224_quant.tflite` (0.5 MB, faster, less accurate)
3. Rename to `mobilenet_v1_int8.tflite` and copy to your SD card at `/models/`
4. In `Stage2_OfflineML.ino`, set `#define TFLITE_ENABLED 1`
5. Reflash the Camera Box

---

## Option B — Train a custom model with Edge Impulse (free, recommended for billiards)

Edge Impulse is a free platform that trains CNN models optimized for microcontrollers and exports them as Arduino libraries. No GPU needed — training runs in their cloud.

### Step-by-step training walkthrough

**1. Create a free account**
- Go to [edgeimpulse.com](https://edgeimpulse.com) → Sign up

**2. Create a new project**
- Click "Create new project" → Name it "Smart Billiards"
- Select "Image classification" or "Object detection"

**3. Connect your Camera Box for data collection (optional)**
- Install Edge Impulse CLI: `npm install -g edge-impulse-cli`
- Run: `edge-impulse-daemon --api-key <your-project-key>`
- Press D7 on the Camera Box to capture labeled training images directly
- Or: collect images with a phone/DSLR and upload manually

**4. Set up classes**
Recommended classes for 8-ball pool:
```
ball_1_yellow, ball_2_blue, ball_3_red, ball_4_purple,
ball_5_orange, ball_6_green, ball_7_maroon, ball_8_black,
ball_9_yellow_stripe, ball_10_blue_stripe, ball_11_red_stripe,
ball_12_purple_stripe, ball_13_orange_stripe, ball_14_green_stripe,
ball_15_maroon_stripe, cue_ball, no_ball
```

**5. Create the Impulse**
- Impulse Design → Add a processing block: "Image" (96×96 or 128×128 RGB)
- Add a learning block: "Transfer learning (Images)"
- Save Impulse

**6. Configure and train**
- Image: Resize to 96×96, RGB color
- Transfer learning: MobileNetV2 0.35 (balances size and accuracy for ESP32-S3)
- Training settings: 20 cycles, learning rate 0.0005
- Click "Start training" — takes ~10 minutes

**7. Test accuracy**
- Model Testing tab → Run → aim for >85% accuracy per class

**8. Deploy as Arduino library**
- Deployment tab → Arduino library
- Select "Quantized (int8)" for smallest model size
- Download ZIP

**9. Install in Arduino IDE**
- Sketch → Include Library → Add .ZIP Library → select the downloaded ZIP
- Note the header name inside the ZIP (e.g., `smart_billiards_inferencing.h`)

**10. Enable in firmware**
- In `Stage2_OfflineML.ino`:
  - Replace the placeholder `#include` with your actual header name
  - Set `#define EDGE_IMPULSE_ENABLED 1`
- Reflash Camera Box

---

## Option C — Google Teachable Machine (simplest, 5 minutes)

1. Go to [teachablemachine.withgoogle.com](https://teachablemachine.withgoogle.com)
2. New Project → Image Project → Standard image model
3. Create classes and upload photos (or use your webcam)
4. Train Model (runs in browser, ~2 minutes)
5. Export Model → TensorFlow Lite → Quantized
6. Download ZIP, extract `.tflite` file
7. Follow Step 4 of Option A above

---

## Generating audio response files

Place 16 kHz mono WAV files in `/audio/` on the SD card for spoken feedback.

**Using macOS built-in TTS (easiest):**
```bash
# Install ffmpeg if not present: brew install ffmpeg
mkdir -p /Volumes/BILLIARDS/audio

for color in yellow blue red purple orange green maroon black white; do
  say -v Zoe -r 160 "${color} ball detected" -o /tmp/${color}.aiff
  ffmpeg -y -i /tmp/${color}.aiff -ar 16000 -ac 1 /Volumes/BILLIARDS/audio/${color}.wav
done

say -v Zoe -r 160 "Locked in" -o /tmp/locked.aiff
ffmpeg -y -i /tmp/locked.aiff -ar 16000 -ac 1 /Volumes/BILLIARDS/audio/locked_in.wav
```

**Using gTTS (Python, cross-platform):**
```bash
pip install gTTS pydub
python3 - <<'EOF'
from gtts import gTTS
from pydub import AudioSegment
import os

phrases = {
    "yellow": "Yellow ball detected",
    "blue":   "Blue ball detected",
    "red":    "Red ball detected",
    "black_8-ball": "Black 8 ball detected",
    "white_cue_ball": "Cue ball",
    "locked_in": "Locked in",
}
for fname, text in phrases.items():
    gTTS(text, lang='en').save(f"/tmp/{fname}.mp3")
    AudioSegment.from_mp3(f"/tmp/{fname}.mp3") \
        .set_frame_rate(16000).set_channels(1) \
        .export(f"/Volumes/BILLIARDS/audio/{fname}.wav", format="wav")
    print(f"Saved {fname}.wav")
EOF
```

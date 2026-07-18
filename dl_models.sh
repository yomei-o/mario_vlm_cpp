#!/bin/bash
set -e
cd "$(dirname "$0")/models"
base=https://huggingface.co
dl(){ echo ">>> $2"; curl -L --fail --retry 3 -C - -o "$2" "$1/resolve/main/$2"; echo "done $2 ($(du -h "$2"|cut -f1))"; }
S=$base/ggml-org/SmolVLM2-2.2B-Instruct-GGUF
Q=$base/ggml-org/Qwen2-VL-2B-Instruct-GGUF
dl "$S" SmolVLM2-2.2B-Instruct-Q4_K_M.gguf
dl "$S" mmproj-SmolVLM2-2.2B-Instruct-Q8_0.gguf
dl "$Q" Qwen2-VL-2B-Instruct-Q4_K_M.gguf
dl "$Q" mmproj-Qwen2-VL-2B-Instruct-Q8_0.gguf
echo "ALL DONE"; ls -la

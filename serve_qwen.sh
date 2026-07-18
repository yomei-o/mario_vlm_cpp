#!/bin/bash
# Start llama-server with Qwen2-VL-2B (smarter). Leave running; then: ./run.sh
LL="/c/prog/llama.cpp-b7097/build/bin/Release"
"$LL/llama-server.exe"   -m models/Qwen2-VL-2B-Instruct-Q4_K_M.gguf   --mmproj models/mmproj-Qwen2-VL-2B-Instruct-Q8_0.gguf   --port 8080 -c 4096 -ngl 0 --threads 8

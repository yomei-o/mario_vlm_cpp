#!/bin/bash
# Run the VLM Mario driver (needs a llama-server up on :8080 and your ROM).
ROM="${ROM:-Super Mario Bros (JU) (PRG 0).nes}"
build/Release/vlm_mario.exe "$ROM" localhost 8080 "${TURNS:-200}" "${HOLD:-14}"
# then: tools/make_gif.sh web/run_vlm.bin docs/mario_vlm.gif

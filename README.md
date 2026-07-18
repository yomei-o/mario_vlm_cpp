# mario_vlm_cpp — VLM が「画面を見て」スーパーマリオをプレイ

DQN（価値ベース強化学習）で 1-1〜1-4 を扱った [mario_dqn_cpp](https://github.com/yomei-o/mario_dqn_cpp)
の続編。今度は **学習ゼロ**。**視覚言語モデル(VLM)** が NES の画面をそのまま見て、
次の操作を言葉で決める——DQN の真逆、汎用モデルによる推論プレイ。

推論は **[llama.cpp](https://github.com/ggml-org/llama.cpp)** のマルチモーダル対応
（`llama-server` の OpenAI 互換 `/v1/chat/completions` に画像を渡す）を利用。CPU で動く小型 VLM
（SmolVLM2 / Qwen2-VL 等）を差し替えて試せる。

## 仕組み

```
[ヘッドレスNES(LaiNES)] --256x240フレーム--> PNG+base64
        ^                                        |
        |                                     HTTP POST /v1/chat/completions
        |                                        v
   Kフレーム分ボタン保持 <-- 行動をパース <-- [llama-server + VLM(+mmproj)]
```

- **ターン制**：VLM が 1 手考える間エミュは停止 → 行動を数フレーム適用 → 次の画面、の繰り返し。
  CPU 推論が数秒/手でも成立する（リアルタイム性は捨て、スループットが落ちるだけ）。
- 行動集合：`RIGHT / RIGHTJUMP / JUMP / LEFT / WAIT`（VLM が単語で回答→パース）。
- NES 基盤（`nes.h/.cpp` + `third_party/laines`）は DQN プロジェクトから流用。
- 依存は llama.cpp（外部プロセス）＋ vendored `httplib.h`（HTTP）＋ `stb_image_write.h`（PNG）。

## 使い方

1. **モデル取得**（`ggml-org` の GGUF、mmproj 同梱）:
   ```bash
   ./dl_models.sh    # models/ に SmolVLM2-2.2B と Qwen2-VL-2B を DL
   ```
2. **llama.cpp をビルド**（`llama-server`）— 例: b7097 を MSVC で
   `cmake -S . -B build -DLLAMA_CURL=OFF && cmake --build build --config Release --target llama-server`。
3. **ドライバをビルド**:
   ```bash
   cmake -S . -B build -G "Visual Studio 17 2022" -A x64 && cmake --build build --config Release
   ```
4. **実行**（別ターミナルで server → driver）:
   ```bash
   ./serve_smolvlm.sh          # or ./serve_qwen.sh   (:8080 で待受)
   ROM="Super Mario Bros (JU) (PRG 0).nes" ./run.sh
   tools/make_gif.sh web/run_vlm.bin docs/mario_vlm.gif   # 録画→GIF
   ```

> **ROM は著作権物のため同梱しません**（各自で用意）。VLM は CPU では 1 手あたり数秒級で、
> 精密なジャンプ timing は苦手 → プレイは荒い。狙いは「学習なしで見て考えて操作する」実証。

## モデル候補（CPU向け・差し替え可）

| モデル | 速度 | 備考 |
|---|---|---|
| SmolVLM2-2.2B | 速い | まず試す用。`serve_smolvlm.sh` |
| Qwen2-VL-2B | 速い | 指示追従・構造化出力が強い。`serve_qwen.sh` |
| Qwen2.5-VL-3B / Gemma3-4B | 中〜遅 | 賢いが CPU では重い |

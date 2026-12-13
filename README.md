# Inkling

An AI chat app for jailbroken Kindles. It runs on the Kindle itself, draws its own screen, and talks straight to the AI service you choose. No computer or companion server sits in between.

Built for the Paperwhite 12th gen class (firmware 5.16.3 and later, `kindlehf`), on the same drawing and input code as Sleeve.

Screenshots of every screen are in `screens/`.

## Status

Version 0.1.0. Tested on a Mac and, on 13 December 2026, on the Kindle itself (Paperwhite, firmware 5.20.2), except for touch.

| Checked | How |
|---|---|
| All four wire formats: streaming, thinking, web search, sources, token counts, errors | `tests/run.sh` on the Mac, and `inkling ask` on the Kindle, against stand-in servers that answer in each provider's own format |
| The screens, from first run to a second question | A script taps through the real UI code. Run on the Mac, and on the Kindle's own panel with pictures read back from the framebuffer |
| Fonts on the Kindle | Inter, the code font, emoji, and Bookerly chosen as the reading font all draw on the panel. A frame takes 23 to 48 ms to draw, a full flash 285 ms |
| The phone setup page | `tests/run.sh` posts to it as a phone would (Mac only) |
| Memory errors | The whole Mac test run passes under AddressSanitizer |
| The 31 hosted provider addresses | Each answered an unauthenticated request with a model list or a "no key" error |
| Real model lists over HTTPS | From the Kindle: OpenRouter, 460 models |

Not checked: touch on the Kindle (the scripted runs call the same code a tap does, but no finger has been on it), a real conversation with a paid provider (no key was at hand), the phone page reached from a real phone, and opening from KOReader.

Inkling won't open while another full-screen app such as Sleeve is open. Close that one first.

## Install

You need a [jailbroken](https://kindlemodding.org) Kindle on firmware 5.16.3 or newer.

**From a computer.** Download `Inkling-<version>.zip` from the [latest release](https://github.com/wasi-master/inkling/releases/latest) and unzip it onto the Kindle's USB drive, merging the folders.

**With KPM**, the KindleModding package manager, in kterm or over SSH:

```sh
kpm add-repo https://wasi-master.github.io/kpm-repo/manifest.json
kpm update
kpm install inkling
```

Then open it from the library tile, from KUAL (Inkling AI chat), or from KOReader's Tools menu. `./deploy.sh` copies your own build over SSH.

## First run

1. Open Inkling. It asks you to add a provider.
2. Choose **Set up from your phone**. The Kindle shows a QR code and a six-digit code.
3. Scan it with a phone on the same Wi-Fi, paste your API key next to the provider, and save.
4. Back on the Kindle, pick a model and ask.

You can also type a key on the Kindle (Providers, then the provider, then Key), but a 100-character key on an e-ink keyboard is slow.

## Providers

Thirty-eight are built in, plus any number of your own.

- **Their own formats:** Anthropic, OpenAI (Responses API), Google Gemini.
- **OpenAI-compatible, hosted:** OpenRouter, xAI, Mistral, DeepSeek, Groq, Perplexity, Cerebras, Together, Fireworks, Cohere, Hugging Face, NVIDIA NIM, SambaNova, Hyperbolic, DeepInfra, Novita, Nebius, Moonshot, Z.ai, Alibaba Qwen, MiniMax, SiliconFlow, GitHub Models, Vercel AI Gateway, Venice, Chutes, Featherless, Ollama Cloud.
- **Need your own address:** Azure OpenAI, Cloudflare Workers AI.
- **On your own computer:** Ollama, LM Studio, llama.cpp, Jan, LiteLLM / Open WebUI / vLLM.
- **Anything else:** add it from the phone page with its address and which of the four formats it speaks.

Model lists are fetched from the provider, so new models appear without an update. Star the ones you use; they move to the top. Any provider's address can be changed, and "Extra request fields" adds your own JSON to every request to that provider.

## What it does

- **Reading.** Answers are laid out as pages, like a book. Markdown is drawn properly: headings, bold and italic, lists (nested, numbered, tick boxes), quotes, tables, rules, links, and code blocks with light shading of keywords, strings and comments. LaTeX maths is set as text with raised and lowered parts. Emoji are drawn in black and white. Bangla is built in, and other scripts fall back to the Kindle's own fonts.
- **Streaming.** The answer appears as it is written, redrawn without flashing. Stop it at any time.
- **Thinking.** Off, light, medium or deep, per conversation. Where a model shows its reasoning, it folds away under "Thought for 12 s".
- **Web search.** For Anthropic, OpenAI, Gemini and OpenRouter. Sources are listed under the answer. Tap one, or any link, for a QR code your phone can open.
- **Attachments.** Screenshots and pictures for models that see, text files, and your highlights from any book (read from My Clippings).
- **Styles.** Named ways of answering (Plain, Brief, Tutor, Editor, and your own), switched per conversation.
- **Conversations.** Named automatically, pinned, renamed, deleted, or saved to the library as a text file you can read like a book.
- **Asking again.** Retry an answer, edit an earlier question, or cut the conversation back to any point.
- **From your phone.** The setup page also sends a long prompt to the Kindle's message box, so you can paste instead of typing.

## Settings

Everything below is changed on the Kindle (Conversations, then Settings) or from the phone page.

| Section | Options |
|---|---|
| Reading | Font (built-in Inter, or any family in the Kindle's fonts folder), text size (8 steps), line spacing, margins, straight right edge, code size, code shading |
| Look | Dark mode, your messages shaded / outlined / plain, model name over answers, clock and battery, ideas on an empty page |
| Answers | Thinking, thinking shown folded or open, web search by default, fit answers to the screen, automatic names, creativity, longest answer, styles, instructions |
| Typing | QWERTY / AZERTY / QWERTZ, Enter sends or starts a new line, automatic capitals, key flash |
| Screen and power | How often a streaming answer redraws, full refresh every N pages, closing when left alone, what the power button does |

The ideas on the empty page are edited from the phone page. All of it lives in `/mnt/us/.inkling/settings.json`, which you can also edit by hand.

## Where things are kept

| Path | What |
|---|---|
| `/mnt/us/extensions/inkling/` | The app, its fonts, the launcher |
| `/mnt/us/.inkling/` | Settings, conversations (`chats/`), model lists, logs |
| `/var/local/inkling/keys.json` | API keys. Kept off the USB drive on purpose |
| `/mnt/us/documents/Inkling/` | Conversations you saved to the library |

Keys are stored as plain text on the Kindle. The setup page sends them over your Wi-Fi without encryption, asks for the code on the Kindle's screen, never shows a saved key back, and stops listening when you leave the setup screen.

## Limits

- Maths is simplified: fractions become `a/b` and stacked limits sit side by side.
- No tool use beyond the providers' own web search. If Anthropic pauses a long search turn, the answer ends there with a note.
- "Creativity" is not sent to Anthropic, whose current API takes no sampling settings.
- The app holds the Kindle awake while open. It closes itself after 20 minutes untouched (changeable), and the power button closes it and puts the Kindle to sleep.
- The keyboard types Latin letters only.

## Building

Needs Zig and Homebrew's cairo, freetype and harfbuzz headers. No Docker.

```sh
./build.sh         # Kindle binary, then package.sh: the zip and KPM package in dist/release
./build-host.sh    # Mac copy, for screenshots and tests
tests/run.sh       # all tests, under AddressSanitizer
build/host/inkling snapshot out/    # every screen as a PNG
```

On the Kindle the same two test modes draw on the real panel and save each screen as a PGM: `INKLING_ARGS="script /tmp/device.script /tmp/out" launch.sh --fg` (see `tests/device.script`).

One thing the Kindle's FreeType does that others don't: it refuses a second font file whose internal names match a font already loaded, with an "out of memory" error. Fonts cut from a variable font must be given their own names (`updateFontNames=True` in fontTools).

The command line helps when a provider misbehaves, on the Mac or over SSH on the Kindle:

```sh
inkling key groq <key>
inkling models groq
inkling ask groq <model> why is the sky blue
```

## Layout

| File | What |
|---|---|
| `src/ai.c` | Providers, request building for the four formats, stream parsing |
| `src/md.c` | Markdown to positioned rows: wrapping, code, tables, maths |
| `src/text.c` | HarfBuzz shaping, font fallback, reading-font families |
| `src/ui.c`, `ui_kb.c`, `ui_pages.c` | The conversation view, the keyboard and message box, the lists |
| `src/web.c`, `package/setup.html` | The phone setup page |
| `src/store.c` | Settings, keys, conversations |
| `src/gfx.c`, `input.c`, `qr.c` | E-ink output, touch, QR codes (from Sleeve) |
| `tests/` | Stand-in providers and the scripts that drive the UI |

Fonts: Inter, JetBrains Mono, Noto Sans Bengali and Noto Emoji, all under the SIL Open Font License.

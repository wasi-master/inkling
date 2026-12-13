#!/bin/sh
# Builds the desktop copy and runs it against the stand-in providers:
# the command line first, then the real screens driven by a script.
#   tests/run.sh
set -e
cd "$(dirname "$0")/.."
T=$PWD/build/test
rm -rf "$T" && mkdir -p "$T/data" "$T/out"
INKLING_TEST_DIR="$T/data" SAN=${SAN:-1} ./build-host.sh
BIN=build/host/inkling
PORT=8765
python3 tests/fake_providers.py $PORT "$T/requests.jsonl" &
SRV=$!
trap 'kill $SRV 2>/dev/null' EXIT
sleep 0.6
B=http://127.0.0.1:$PORT
$BIN key openrouter test-key $B/openai/v1
$BIN key groq test-key $B/openai/v1
$BIN key openai test-key $B/responses/v1
$BIN key anthropic test-key $B/anthropic/v1
$BIN key google test-key $B/gemini/v1beta
$BIN key mistral wrong-key $B/openai/v1
fail=0
check() {  # name, expected text, command...
    name=$1; want=$2; shift 2
    out=$("$@" 2>"$T/err.txt") || true
    printf '%s\n' "$out" >"$T/out.txt"
    if cat "$T/out.txt" "$T/err.txt" | grep -q -- "$want"; then echo "ok   $name"; else echo "FAIL $name: wanted \"$want\""; echo "$out" | head -5; head -5 "$T/err.txt"; fail=1; fi
}
check "chat completions"           "scatters short" $BIN ask groq fast-model why is the sky blue
check "  thinking shown"           "Rayleigh scattering explains" $BIN ask groq fast-model why
check "  usage"                    "tokens in 21 out 34" $BIN ask groq fast-model why
check "  plainer request retried"  "scatters short" $BIN ask groq strict-model why
check "  <think> tags"             "The answer is 42" $BIN ask groq think-tags why
check "  <think> to thinking"      "Let me think about it" $BIN ask groq think-tags why
check "  a server that won't stream" "A whole answer" $BIN ask groq whole why
check "  missing model"            "doesn't know this model" $BIN ask groq missing why
check "  wrong key"                "refused the key" $BIN ask mistral fast-model why
check "  web through OpenRouter"   "example.org/sky" env INKLING_WEB=1 $BIN ask openrouter fast-model why
check "responses"                  "scatters short" $BIN ask openai fast-model why
check "  reasoning summary"        "Rayleigh scattering explains" $BIN ask openai fast-model why
check "  web search"               "example.org/r" env INKLING_WEB=1 $BIN ask openai fast-model why
check "anthropic"                  "scatters short" $BIN ask anthropic claude-opus-5-5 why
check "  thinking"                 "Rayleigh scattering explains" $BIN ask anthropic claude-opus-5-5 why
check "  web search, cited"        "\[1\] https://example.org/b" env INKLING_WEB=1 $BIN ask anthropic claude-opus-5-5 why
check "  older model"              "scatters short" $BIN ask anthropic old-model why
check "gemini"                     "scatters short" $BIN ask google gemini-test why
check "  thoughts"                 "Rayleigh scattering explains" env INKLING_THINK=3 $BIN ask google gemini-test why
check "  grounding"                "example.org/g" env INKLING_WEB=1 $BIN ask google gemini-test why
check "title"                      "Why the sky is blue" env INKLING_TITLE=1 $BIN ask anthropic claude-opus-5-5 why
check "models: chat completions"   "strict-model" $BIN models groq
check "models: no embeddings"      "fast-model" sh -c "$BIN models groq | grep -v embedding"
check "models: anthropic"          "Claude Opus 5.5" $BIN models anthropic
check "models: gemini"             "gemini-test" $BIN models google
if grep -q '"temperature"' "$T/requests.jsonl"; then echo "FAIL a sampling setting was sent unasked"; fail=1; fi
# the screens, start to finish
$BIN script tests/flow.script "$T/out" >"$T/flow.txt" 2>"$T/flow.err" || { echo "FAIL screens"; cat "$T/flow.err"; fail=1; }
grep -q "title: Why the sky is blue" "$T/flow.txt" && echo "ok   screens: asked, answered, named" || { echo "FAIL screens: title"; tail -5 "$T/flow.txt"; fail=1; }
grep -q "\[ai claude-opus-5-5\] The sky is" "$T/flow.txt" && echo "ok   screens: answer kept" || { echo "FAIL screens: answer"; fail=1; }
# the setup page a phone opens
$BIN script tests/web.script "$T/out" >"$T/web.txt" 2>"$T/web.err" &
WPID=$!
for i in 1 2 3 4 5 6 7 8 9 10; do [ -s "$T/code.txt" ] && break; sleep 0.3; done
CODE=$(cat "$T/code.txt" 2>/dev/null)
W=http://127.0.0.1:8377
post() { curl -s -m 5 -H "X-Code: $2" -H "Content-Type: application/json" -d "$3" "$W$1"; }
check "setup: page served"       "Inkling setup" curl -s -m 5 $W/
check "setup: wrong code refused" "Wrong code" post /api/account 000000 '{"id":"xai","key":"k"}'
check "setup: state has no keys"  '"has_key":true' sh -c "curl -s -m 5 -H 'X-Code: $CODE' $W/api/state | grep -v test-key"
check "setup: key saved"          '"ok":true' post /api/account "$CODE" '{"id":"xai","key":"xai-from-phone","extra":"{\"top_p\": 0.9}"}'
check "setup: setting changed"    '"ok":true' post /api/settings "$CODE" '{"options":{"text_size":6,"bubble":1},"instructions":"Be kind."}'
check "setup: style added"        '"ok":true' post /api/style "$CODE" '{"name":"Pirate","text":"Talk like a pirate."}'
check "setup: prompt sent"        '"ok":true' post /api/prompt "$CODE" '{"text":"A question typed on the phone"}'
wait $WPID || { echo "FAIL setup script"; cat "$T/web.err"; fail=1; }
check "setup: key on the Kindle"  "xai-from-phone" cat "$T/data/keys/keys.json"
check "setup: extra fields kept"  "top_p" cat "$T/data/keys/keys.json"
check "setup: settings kept"      '"text_size":	6' cat "$T/data/settings.json"
check "setup: style kept"         "Pirate" cat "$T/data/settings.json"
[ $fail = 0 ] && echo "all passed" || { echo "some failed"; exit 1; }

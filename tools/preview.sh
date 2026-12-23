#!/bin/sh
# sh tools/preview.sh: build/preview/p<N>.html, FruitBasket's own preview of every page (FRUITBASKET as in wsl-build.sh)
cd "$(dirname "$0")/.." || exit 1
export FRUITBASKET="${FRUITBASKET:-$(cd .. && pwd)/fruitbasket-v0.3.7-official}"
make layout >/dev/null || exit 1
mkdir -p build/preview
for p in 0 1 2 3 4 5 6 7 8; do
    python3 "$FRUITBASKET/sdk/tools/render.py" . --no-png --int PhoneNav._widgetHeaderText=$p --int PhoneNav._widgetSubheaderText=$p --out build/preview/p$p.html || exit 1
done

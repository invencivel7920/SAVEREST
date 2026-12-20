#!/bin/sh
# Testes de logica em PC (API do Switch simulada). Uso: sh tests/run_tests.sh
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT

B="$T/bk/0100000000010000"
mkdir -p "$T/bk/0100000000040000/Meteor_user_1a2b3c4d" "$B/Undertale_user_1a2b3c4d/sub" "$B/Undertale_user_ffffffff" \
         "$T/bk/0100000000020000/Smash_user_00000000" \
         "$T/bk/0100000000030000/Zelda_user_99999999" "$T/work" "$T/save"
echo hello > "$B/Undertale_user_1a2b3c4d/file0.dat"
head -c 2500000 /dev/urandom > "$B/Undertale_user_1a2b3c4d/sub/big.bin"
echo data > "$T/bk/0100000000040000/Meteor_user_1a2b3c4d/data.dat"
echo x > "$B/Undertale_user_ffffffff/a"
echo y > "$T/bk/0100000000020000/Smash_user_00000000/s"
echo z > "$T/bk/0100000000030000/Zelda_user_99999999/z"
printf 'titulo,pasta,uid\nUndertale,"JKSV_PRONTO/0100000000010000/Undertale_user_1a2b3c4d/",1A2B3C4D00000000AABBCCDD11223344\nZelda,Zelda_user_99999999,deadbeefdeadbeefdeadbeefdeadbeef\n' > "$T/bk/manifest.csv"

gcc -std=gnu11 -Wall -Wextra -Wno-unused-function -Wno-format-truncation \
    -I"$HERE/stub" \
    -DBACKUP_ROOT="\"$T/bk\"" -DWORK_DIR="\"$T/work\"" -DSAVE_ROOT="\"$T/save/\"" \
    -DFIXTURE="\"$T\"" \
    "$HERE/test_logic.c" "$HERE/../source/userbin.c" "$HERE/../source/names.c" "$HERE/stub/aes_soft.c" -o "$T/test_logic"
echo "== logica de restauracao"
"$T/test_logic" | tail -1

echo "== nomes dos jogos (normalizacao, JSON, cache, titledb)"
for CH in 7 65536; do
    gcc -std=gnu11 -Wall -Wextra -I"$HERE/stub" -DNAMES_CHUNK=$CH -DFIXTURE_DIR="\"$T\"" "$HERE/test_names.c" -o "$T/test_names_$CH"
    "$T/test_names_$CH" | tail -1
done
echo "== http.c com libcurl (so sintaxe)"
gcc -std=gnu11 -fsyntax-only -Wall -Wextra -DHAVE_CURL -I"$HERE/stub" -I"$HERE/stub/curl" "$HERE/../source/http.c" && echo "ok"

echo "== leitor de user.bin"
if python3 -c "import cryptography" 2>/dev/null; then
    mkdir -p "$T/fx"
    python3 "$HERE/make_fixture.py" "$T/fx"
    gcc -std=gnu11 -Wall -Wextra -I"$HERE/stub" -DFIXTURE="\"$T/fx\"" \
        "$HERE/test_userbin.c" "$HERE/../source/userbin.c" "$HERE/stub/aes_soft.c" -o "$T/test_userbin"
    "$T/test_userbin" | tail -1
else
    echo "python3 com o modulo 'cryptography' ausente: testes do user.bin pulados"
fi

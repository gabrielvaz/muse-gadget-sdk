#!/usr/bin/env bash
# Grava tudo no SenseCAP Watcher de uma vez: firmware (Muse com apps, gravador e clips),
# os apps Lore e Gravador, as falas do Lore e a ligação do Gravador com este Mac.
#
#   apps/gravador/gravar_no_watcher.sh            (de esp32/, com o Watcher na USB)
#   apps/gravador/gravar_no_watcher.sh --sem-falas  pula o envio das falas do Lore (~5 min)
#
# Para no primeiro erro e diz em que passo parou; pode rodar de novo do início.
set -euo pipefail
cd "$(dirname "$0")/../.."          # esp32/
PY="$HOME/gadget-venv/bin/python"   # com pyserial
FALAS=1
[ "${1:-}" = "--sem-falas" ] && FALAS=0

passo() { printf '\n\033[1m%s\033[0m\n' "$*"; }
falha() { printf '\n\033[31mParou no passo: %s\033[0m\n' "$PASSO"; }
trap falha ERR

PASSO="1/7 achar o Watcher na USB"; passo "$PASSO"
PORTA=$("$PY" -c 'import sys; sys.path.insert(0, "tools/muse"); from chat import pick_port; print(pick_port())') || {
    echo "Ligue o Watcher na USB com um cabo de dados e rode de novo."; exit 1; }
echo "Watcher em $PORTA"

PASSO="2/7 compilar o firmware (rápido se nada mudou)"; passo "$PASSO"
MUSE_APPS=1 tools/muse/board.sh build watcher > /tmp/gravar_build.log 2>&1 || {
    tail -20 /tmp/gravar_build.log; false; }
ls -l build-muse-sensecap-watcher-apps/muse-gadget.bin | awk '{print "firmware:", $5, "bytes"}'

PASSO="3/7 gravar o firmware (cerca de 5 min)"; passo "$PASSO"
MUSE_APPS=1 tools/muse/board.sh flash watcher "$PORTA"

PASSO="4/7 ligar os apps no Watcher"; passo "$PASSO"
echo "Espere o Watcher ligar. Depois, nele: Settings > Run apps > ligado (ele reinicia)."
read -r -p "Quando ele tiver reiniciado, aperte Enter aqui... " _
sleep 5

PASSO="5/7 instalar os apps Lore e Gravador"; passo "$PASSO"
"$PY" tools/muse/app.py --port "$PORTA" --install-file apps/lorcana/lore.wasm
"$PY" tools/muse/app.py --port "$PORTA" --install-file apps/gravador/gravador.wasm

if [ "$FALAS" = 1 ]; then
    PASSO="6/7 enviar as falas do Lore (cerca de 5 min)"; passo "$PASSO"
    "$PY" apps/lorcana/tools/audio.py build
    "$PY" apps/lorcana/tools/audio.py upload --port "$PORTA"
else
    passo "6/7 falas do Lore: puladas (--sem-falas)"
fi

PASSO="7/7 ligar o Gravador a este Mac"; passo "$PASSO"
apps/gravador/mac/gravador.py instalar
apps/gravador/mac/gravador.py watcher --port "$PORTA"

trap - ERR
passo "Pronto. Teste:"
echo "1. No Watcher: Apps > Gravador > Gravar; fale 1 minuto; Parar."
echo "2. Deixe o Watcher na tomada: em ~1 min a transcrição aparece em iCloud Drive > Watcher > Reuniões."
echo "3. Se não aparecer: tail ~/Gravador/gravador.log"

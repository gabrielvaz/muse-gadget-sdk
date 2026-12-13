# Lore: marcador de Lorcana como app do Muse

Marcador de lore de Disney Lorcana para dois jogadores. Roda como app
WebAssembly no launcher do firmware oficial do Muse (compilado com
`MUSE_APPS=1`), ao lado dos outros apps, no SenseCAP Watcher.

Na vitória, toca uma fala gravada e uma fanfarra **sem internet**. Os áudios
ficam no flash do próprio Watcher, na partição `files`, e o firmware os toca
pelo dispositivo `clips` (`components/muse/muse_clips.c`).

## Instalar

Comandos a partir de `esp32/`, com o ESP-IDF v6.0.3 ativo:

```sh
# 1. Firmware Muse com apps (perfil Wi-Fi do Watcher)
MUSE_APPS=1 tools/muse/board.sh flash watcher

# 2. No Watcher: Settings > Run apps (o aparelho reinicia)

# 3. Os áudios: gera os WAVs e copia pelo cabo USB (uma vez só)
python3 apps/lorcana/tools/audio.py build
python3 apps/lorcana/tools/audio.py upload

# 4. O app
cd components/muse_apps/sdk
~/gadget-venv/bin/python build.py ../../../apps/lorcana/lore.c \
    ../../../apps/lorcana/lore_core.c -o ../../../apps/lorcana/lore.wasm
cd ../../..
python3 tools/muse/app.py --install-file apps/lorcana/lore.wasm
```

Depois abra **Apps** no Settings do Watcher e escolha **Lore**.

## Sons da vitória

| Pasta no Watcher | O que tem | De onde vem |
|---|---|---|
| `/lorcana/voz/zero` | Falas para 20 a 0 | `voices/voices.bin` |
| `/lorcana/voz/lavada` | Falas para vitória larga | idem |
| `/lorcana/voz/virada` | Falas para virada | idem |
| `/lorcana/voz/acirrado` | Falas para jogo apertado | idem |
| `/lorcana/voz/normal` | Falas para vitória comum | idem |
| `/lorcana/voz/todos` | Falas que servem para qualquer vitória | idem |
| `/lorcana/fanfarra` | 8 melodias (uma original e clássicos em domínio público) | `tools/audio.py` |

Em cada vitória o app pede uma fala da pasta do tipo de vitória ou da
`todos`, e depois uma fanfarra. O firmware sorteia o arquivo e não repete o
último. Desfazer a vitória (tocar −1) corta o som.

Para trocar as falas, edite `voices/phrases.tsv`, gere o `voices.bin` de novo
(`voices/gen_voices.py`) e rode `build` e `upload`.

Para usar suas próprias músicas no lugar das melodias (elas não vão para o
git):

```sh
python3 apps/lorcana/tools/audio.py music "Hakuna Matata.mp3" --at 35
python3 apps/lorcana/tools/audio.py upload
```

Cada música vira 15 s a partir de `--at` segundos, com fade no fim.

## Uso

| Gesto | Efeito |
|---|---|
| Tocar no lado direito ou esquerdo de uma metade | +1 ou −1 para aquele jogador |
| Segurar o toque | abre o menu |
| Arrastar da esquerda para a direita | abre o gráfico, no sentido de quem arrasta |
| Arrastar da direita para a esquerda | abre o menu; no gráfico, volta |
| Girar a roda | +1 ou −1 para o jogador selecionado |
| Clicar a roda | troca o jogador selecionado |
| Segurar a roda 1 s | "Zerar os dois?": clicar zera, girar cancela |
| Segurar a roda 2 s | fecha o app (regra do firmware Muse) |

O menu tem Zerar, Volume, Brilho, Tema, Sair e Fechar. Quem chega a 20 aparece
como "VENCEU!", com o número pulsando e confete. 5 s depois abre o gráfico da
partida.

## Limites atuais

- O placar zera quando o app fecha.
- Não há clique nos toques (só a vitória tem som).
- Se o Muse estiver ouvindo ou falando, a fala da vitória não toca.
- O dispositivo `clips` só existe no firmware deste fork, não no oficial.

## Testes

```sh
cd esp32/apps/lorcana
cc -std=c11 -Wall -Wextra -O1 -g -fsanitize=address,undefined \
   tests/test_lore_app.c lore_core.c -o /tmp/test_lore && /tmp/test_lore
cc -std=c11 -Wall -Wextra -O1 -g tests/core_test.c lore_core.c -o /tmp/core_test && /tmp/core_test
```

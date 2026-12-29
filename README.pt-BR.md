# Módulo do Streamerz para o OBS

Um módulo opcional do OBS Studio que dá ao [Streamerz](https://github.com/PedroZamecki/streamerz) mais do que o
obs-websocket sozinho consegue. Ele responde a alguns pedidos pela conexão que o Streamerz já tem (o
vendor `streamerz` do obs-websocket), não abre nenhuma porta e não faz nada até ser chamado.

- **Ligações de cena que o próprio OBS troca.** Com o Aitum Vertical, uma ligação entre uma cena principal e uma
  vertical é gravada como do próprio Aitum, então a tela vertical muda junto com a cena principal, sem
  espera, mesmo com o Streamerz fechado.
- **A imagem do próprio OBS na página Transmissão.** A cena como o OBS já a desenhou, mostrada direto da placa de
  vídeo (Linux) ou por memória compartilhada, em vez de desenhar os overlays uma segunda vez.
- **Filmes.** Toca as partes em movimento de um overlay que nunca reagem por cerca de um décimo do que a página ou um
  vídeo custam, inclusive as transparentes.
- **Transições.** Adiciona, muda e remove stingers e outras transições, o que o obs-websocket não consegue.
- **A lista de cenas do Aitum, em dia.** Cenas verticais criadas no Streamerz aparecem lá na hora.
- **Achar fontes pesadas.** Um perfil de um segundo do que o OBS gasta em cada fonte e filtro.

Precisa de um OBS 32 ou 33 de 64 bits no Windows ou no Linux.

## Instalar

O Streamerz baixa, confere e instala para você: **Configurações > Complementos**. Ele pergunta antes, guarda uma cópia
do que substitui e nunca fecha o OBS. Deixe o OBS aberto durante a instalação e reinicie-o quando quiser usar a versão nova.

À mão, com o OBS fechado, coloque o arquivo do [último lançamento](../../releases/latest) em:

| Sistema | Pasta |
| --- | --- |
| Linux | `~/.config/obs-studio/plugins/streamerz-obs/bin/64bit/streamerz-obs.so` |
| Windows | `%ProgramData%\obs-studio\plugins\streamerz-obs\bin\64bit\streamerz-obs.dll` |

Para removê-lo, feche o OBS e apague a pasta `streamerz-obs`. As ligações já gravadas continuam no OBS.

## Compilar

Você precisa do CMake, de um compilador C++17 e do Qt 6 (a versão do próprio OBS ou mais antiga).

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DSTREAMERZ_OBS_SDK=ON   # pinned OBS headers, as releases
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DSTREAMERZ_OBS_TEST=ON  # the OBS installed here, with tests
cmake --build build
env -u WAYLAND_DISPLAY LIBGL_ALWAYS_SOFTWARE=1 xvfb-run -a ctest --test-dir build --output-on-failure
```

O segundo também precisa dos cabeçalhos do SIMDe no Linux. Uma versão de desenvolvimento do Streamerz ao lado desta
pasta encontra a compilação sozinha e a oferece em **Complementos**, onde **Compilar de novo** executa estes comandos.

Os testes rodam o módulo dentro de um libobs isolado, nunca no seu OBS.

Os pedidos estão descritos em [docs/PROTOCOL.md](docs/PROTOCOL.pt-BR.md). Como as mudanças são feitas e lançadas está no
[AGENTS.md](AGENTS.md).

## Licença

GPL-2.0 ou posterior, como o OBS Studio. Veja [LICENSE](LICENSE).

## Filtros de rosto opcionais

Um segundo módulo, o `streamerz-face`, coloca visuais no rosto do próprio streamer: óculos, chapéus, animais, maquiagem,
deformações e efeitos. Ele é compilado, lançado e instalado à parte, e nada dele está no módulo acima.

- [docs/FACE.md](docs/FACE.pt-BR.md): como funciona, quanto custa, compilação e testes.
- [docs/LOOKS.md](docs/LOOKS.pt-BR.md): como desenhar um visual.

Ele é GPL-3.0 ou posterior, com os modelos MediaPipe do Google (Apache-2.0) e o ncnn (BSD-3-Clause).

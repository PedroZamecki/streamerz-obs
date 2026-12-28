# Visuais

Um visual é um pequeno arquivo JSON: o que um rosto usa. Os da galeria estão em [face/looks](../face/looks), um arquivo cada,
e um visual próprio pode ser enviado como texto (`art`, veja [PROTOCOL.md](PROTOCOL.pt-BR.md)). São só números e nomes: ele não
abre um arquivo nem executa nada. Um que não está certo é recusado com o motivo, e o que estava em uso continua.

```json
{
  "id": "nose", "group": "animals", "on": "nose",
  "parts": [{"shape": "ball", "size": [1.2, 1.2, 1.2], "at": [0, -0.8, 7.6], "color": "#d8121f", "shine": 1}],
  "paint": [{"on": "lips", "color": "#c4203f", "strength": 0.8}],
  "magic": [{"what": "heart", "from": "cheek", "mirror": true, "when": "smile"}]
}
```

## Importar no OBS

Clique em **Importar** na Galeria do Streamerz. Escolha um arquivo JSON com as imagens ou modelos ao lado,
ou escolha um GLB e uma posição, como Olhos ou Testa. O nome forma o id do desenho. Um nome novo
adiciona um desenho; o nome de um que você já importou o atualiza, com a prévia, e mantém o atalho
dele. Se os arquivos novos forem recusados, o desenho antigo fica. Um visual e um efeito não podem tomar
o nome um do outro. Um desenho em uso continua na versão antiga até você tirá-lo e usá-lo de novo.
A galeria
desenha uma prévia num manequim antes de adicionar o desenho. JSON com `effect.duration` vai para
Efeitos. Todos os outros desenhos, inclusive um GLB sozinho, vão para Visuais.

O OBS copia o desenho, os arquivos que ele usa e uma prévia pequena para
`plugin_config/streamerz-face/gallery` dentro da pasta de configurações dele. Você pode mover os originais.
**Abrir pasta** mostra as cópias. Clique com o botão direito numa imagem importada ou use **Remover da galeria** para tirá-la
da galeria. Antes, tire o visual de todas as fontes. Isso apaga a cópia da galeria, então guarde
os originais para importar de novo.

Para um desenho salvo no Streamerz, use `obs_face` com `op: save_design` e `look: own:NAME`.
Use o id devolvido com `add` para um visual ou `play` para um efeito.

## Onde as coisas ficam

Tudo é medido em centímetros numa cabeça que olha para você: para a direita, para cima e na sua direção. Alguns lugares nela:

| | direita | cima | para a frente |
| --- | --- | --- | --- |
| meio de um olho | 3.2 | 2.6 | 4 |
| ponta do nariz | 0 | -1.1 | 7.5 |
| boca | 0 | -4.4 | 5.9 |
| queixo | 0 | -9.4 | 4.3 |
| topo da testa | 0 | 8.3 | 4.5 |
| orelha | 7.7 | 1 | -2.4 |

A cabeça na tela é medida para combinar, então um visual serve em qualquer rosto. `mirror` acrescenta o mesmo do outro lado.

Um lugar também pode ter nome: `forehead`, `brows`, `brow`, `eyes` (entre eles), `eye`, `nose`, `lip` (acima da boca),
`mouth`, `corner`, `chin`, `jaw`, `cheek`, `temple`, `ear`, ou um ponto da malha de rosto do MediaPipe, de 0 a 467.

`when` espera uma expressão: `mouth` (aberta), `brows` (levantadas), `smile`, `blink`, `wink_left`, `wink_right` (da
pessoa), `kiss`. Cores são `#rrggbb`. `dye: true` marca o que recebe a cor que a pessoa escolhe.

## O visual inteiro

| | |
| --- | --- |
| id, group | o nome dele, e um de animals, glasses, hats, makeup, paint, shape, magic, season, colour, room |
| when | o visual inteiro só durante uma expressão |
| on | o lugar em que as partes se penduram (`eyes`) |
| fit | true: cresce com a largura da cabeça |

## parts: formas sólidas

A cabeça esconde o que passa para trás dela, e luz, sombra e reflexos vêm sozinhos.

| shape | a partir de |
| --- | --- |
| ball | `size`: o raio em cada direção |
| lathe | `line`: pontos (distância do meio, altura), girados como num torno de oleiro |
| tube | `line` no espaço, `radius` (um, ou alguns ao longo da linha), `closed`, `flat` (achatado na profundidade) |
| plate | `line`: um contorno, `thick`, `puff` (estufa no meio), `centre` |

`round` é o quanto a linha é suave entre os pontos (6; 1 mantém os cantos). `size`, `turn` (graus em torno de direita, cima e
para a frente) e `at` o posicionam. `around` o repete em círculo, `out` afastado do meio. `curve` o dobra para trás nas
laterais e `lift` para cima, por um raio.

`color`, e `to` no topo. De 0 a 1: `shine`, `metal`, `glow`, `fuzz` (pelo, feltro), `clear` (1 é opaco, menos é
vidro). `sway`: centímetros que o topo fica para trás quando a cabeça se move; negativo para o que pende para baixo.

## paint: na pele

`on` indica um lugar (`lips`, `brow`, `eye`, `lid`, `upper lash`, `lower lash`, `face`), ou `line` tem pontos (direita, cima)
de um contorno. `closed: false` com `width` faz uma linha, e `taper` afina as pontas. `soft` é a largura da borda,
`strength` vai de 0 a 1. A pintura nunca cobre os olhos em si nem o interior da boca.

`mode`: `tint` (como maquiagem, a pele aparece por baixo), `cover` (como pintura de rosto), `soften` (suaviza a pele, sem cor).

## bends: outra forma

`at` um lugar, `reach` [direita, cima] em centímetros, `size` (0.45 a 3: 1.5 é uma vez e meia maior), `move` [direita, cima],
`mirror`, `when`. Nada fora do alcance se move. Um `move` de mais de 0.6 do alcance dobraria a imagem e é recusado.

## magic: efeitos

`what`: `heart`, `star`, `sparkle`, `bubble`, `snow`, `tear`, `confetti`, `note`, `flower`, `kiss`, além de `rainbow` e
`fire`, que saem da boca. `from` um lugar, `area` em volta dele, `when`, `mirror`. `rate` por segundo, `size`,
`speed`, `fall` (negativo sobe), `life` em segundos, `spread` e `angle` em graus, `color` ou `colors`.

## tone: a imagem inteira

`gray` e `edge` (cantos mais escuros) de 0 a 1. `warm`, `contrast` e `bright` de -1 a 1. Um visual só com tone
nem procura um rosto.

## behind: o quarto

O que acontece com tudo o que não é uma pessoa, cada um de 0 a 1: `clear` (1 remove, e aparece o que estiver embaixo da câmera na
cena), `blur`, `dim` e `gray`. Um visual só com isso não procura um rosto. Junto com parts ou paint,
eles são desenhados por cima, então um chapéu nunca é cortado.

```json
{"id": "stage", "group": "room", "behind": {"dim": 0.8, "blur": 0.4}}
```

Enquanto o modelo não está pronto, ou depois que a placa de vídeo falhou, tudo conta como quarto: ele nunca aparece por acidente.
Precisa de uma placa com OpenGL 4.3 ou Direct3D 11. Em outra, é recusado com o motivo.

## Limites

64 KiB de texto, 96 peças, 60.000 vértices, 16 bends e 8 efeitos num visual, 12 visuais ao mesmo tempo.

Depois de mudar um visual da galeria, veja-o com `scripts/face-gallery.sh` ([FACE.md](FACE.pt-BR.md)).

## Trazer um modelo

Para um primeiro teste, exporte um objeto rígido como um arquivo glTF 2 binário. Ponha a origem onde a ponte dos óculos
toca o nariz. As posições são em metros, então um par de óculos tem cerca de 0.14 de largura. Num pedido ao filtro, use
`{"model":"/home/me/shades.glb","on":"eyes","size":100}` como camada. Os controles normais de posição, ângulo, opacidade e
tamanho funcionam nele. A câmera nunca fornece um modelo nem um nome de arquivo.

Use um único buffer embutido, malhas de triângulos, posições e normais em float, índices sem sinal e o primeiro conjunto UV
(pares de float). As normais são calculadas se faltarem. Cor do material, mapas de metálico, rugosidade, oclusão, emissão, alfa
e normal em espaço tangente são amostrados nos **vértices** ao carregar. Isso troca o detalhe fino de textura em superfícies
esparsas por nenhuma leitura extra de textura no desenho. Exporte tangentes para mapas de normais. O shader usa o nível de
luz do rosto, o reflexo do ambiente dele e a profundidade da cabeça. Um modelo que fica num lugar só, levado até lá
com `keys` ou não, ganha uma sombra de contato suave estimada pelos vértices. Ele não enxerga fios de cabelo um a um.

A primeira animação se repete. Anime translação, rotação ou escala uniforme positiva de uma única raiz sem
transformação inicial. Use STEP ou LINEAR e até 1024 quadros-chave por canal. Ponha as partes estáticas sob essa raiz.
Skins, morph targets, arquivos separados, compressão e extensões obrigatórias não são aceitos.

Mantenha a animação inteira a até 60 cm da âncora, o GLB abaixo de 8 MiB, o JSON abaixo de 512 KiB, 256 nós,
24 níveis, 60000 vértices e 100000 triângulos. Embuta no máximo oito imagens PNG ou JPEG de até 2048 por 2048
e 32 MiB decodificados no total. Um modelo recusado deixa o visual anterior em uso.

## Pastas editáveis

Ponha um arquivo `look.json` numa pasta com as imagens e os modelos que ele usa. Comece com este arquivo.

```json
{
  "id": "orbit", "group": "hats", "on": "forehead",
  "variables": {
    "size": {"min": 0.2, "max": 1.5, "default": 0.65},
    "ink": {"default": "#e9af51"}
  },
  "parts": [
    {"shape": "ball", "size": "$size", "at": [0, 11, 3], "metal": 0.8, "color": "$ink", "sway": 0.4}
  ],
  "keys": [
    {"seconds": 0, "move": [0, 0, 0], "scale": 1},
    {"seconds": 1, "move": [0, 0.5, 0], "scale": 1.1},
    {"seconds": 2, "move": [0, 0, 0], "scale": 1}
  ]
}
```

Uma referência substitui um valor. Números têm um mínimo e um máximo. Cores usam seis dígitos hexadecimais.
Envie `values` junto com a camada para trocar os padrões. Um presente pode mudar o tamanho substituindo uma camada com a mesma chave.
Os keys se repetem, com interpolação linear em segundos. Move é em centímetros, scale é uniforme e turn é em graus
em torno dos três eixos. Use `when` para gatilhos de expressão e `sway` para molas nas partes.

Para um modelo, use `"model":"shades.glb"`. Para uma imagem, use `"image":"ears.png"`. Ponha os arquivos ao lado do JSON,
sem caminho nem URL. Uma folha de sprites dispõe os quadros numa única linha horizontal. Defina `frames` e `fps`.

## Conferir e renderizar

Compile os testes de [FACE.md](FACE.pt-BR.md) uma vez. Estes comandos usam uma libobs isolada e o manequim. Eles nunca
abrem o OBS Studio nem uma câmera. No Linux, execute o comando de renderização numa tela privada, como mostrado.

```sh
build/face-test check examples/orbit/look.json
scripts/on-card.sh build/face-test render examples/orbit/look.json orbit.ppm
scripts/on-card.sh build/face-test render examples/orbit/look.json orbit.rgba 90
ffmpeg -f rawvideo -pixel_format rgba -video_size 800x800 -framerate 30 -i orbit.rgba -pix_fmt yuv420p orbit.mp4
```

O último número é a contagem de quadros, de 2 a 300 para um filme. Uma imagem parada é um PPM de 800 por 800. Para os campos
editáveis, veja [look.schema.json](look.schema.json). Execute `check` para validar os arquivos e a geometria de verdade.
No OBS, envie uma camada com `design` definido como o caminho absoluto do arquivo JSON. Para aplicar uma edição, envie `add`
de novo com a mesma chave. Uma edição que falha deixa em uso a última versão boa. O `art` inline pode usar keys, variáveis
e shaders. Só um desenho local pode citar arquivos próprios.

## Um shader para a imagem inteira

O último `shader` ativo roda depois do tone. Este exemplo desloca a cor e passa uma faixa fraca pela imagem.

```json
{"shader":{"red":[1.04,0,0,0.02],"blue":[0.05,0,0.95,0],"wave":[6,3,-2,0],"gain":[0.05,0.01,-0.02,-0.12]}}
```

Cada um de `red`, `green` e `blue` é uma linha que multiplica [red, green, blue, 1]. Linhas ausentes deixam o canal como está.
A onda é o seno do produto escalar de `wave` e [u, v, segundos, 1], com UVs de 0 a 1. A amplitude são
os três primeiros valores de `gain`. O último soma um múltiplo do quadrado da distância até o centro. Os resultados ficam entre
0 e 1 e mantêm o alfa original. Cada linha tem quatro números de -4 a 4, ou de -100 a 100 para wave.
O programa tem um orçamento fixo de instruções. Ele não pode fazer loops, abrir outras texturas nem compilar código no driver.

## Desenhos para começar

Copie um com os arquivos que ele cita e mude-o. Lynx, Brass, Petal e Ember estão na galeria. As imagens e os
modelos deles estão dentro do módulo, então uma cópia que mantém o nome `lynx.png` ou `brass.glb` funciona sem o arquivo.
Orbit, Veil e Corona são só exemplos.

| Desenho | O que mudar primeiro |
| --- | --- |
| [Lynx](../face/looks/lynx.json) | Edite o desenho da orelha em [lynx.svg](../face/looks/lynx.svg), exporte-o como um PNG com 900 de largura e ajuste os keys. |
| [Brass](../face/looks/brass.json) | Ponha outro modelo rígido ao lado do visual e mude o nome do arquivo. Mantenha o [crédito do modelo](../face/looks/brass.pt-BR.md) ao compartilhar este. |
| [Petal](../face/looks/petal.json) | Mova sardas e pétalas uma a uma na pele. |
| [Ember](../face/looks/ember.json) | Edite a matriz de cores ou deixe a onda mais lenta. Não precisa de rastreamento. |
| [Veil](../examples/veil/look.json) | Escolha outro tom para os lábios ou encurte a ponta do delineado. |
| [Corona](../examples/corona/look.json) | Mude o arco da faixa ou a mola de uma estrela. |

Para medir um, use `scripts/on-card.sh build/face-test bench 1920 1080 60 5 @face/looks/lynx.json`.

## Efeitos de uma vez

Um efeito é um visual com um objeto `effect` a mais. Valem o mesmo [esquema](look.schema.json), as mesmas regras de arquivos locais,
emissores de partículas, peças 3D, carregador de GLB e quadros-chave. Comece com
[BONK](../face/effects/bonk.json), [Duck](../face/effects/duck.json), [Pie](../face/effects/pie.json),
[Abduct](../face/effects/abduct.json) ou [Tomato](../face/effects/tomato.json).

```json
{
  "id": "pop",
  "effect": {"duration": 1.5, "impact": 0.4, "stars": true},
  "parts": [{"shape":"ball","at":[0,-1,8],"size":2,"color":"#ef235a","shine":1}],
  "keys": [
    {"seconds":0,"move":[-12,6,0],"scale":0.1},
    {"seconds":0.4,"scale":1.3},
    {"seconds":0.6,"scale":1},
    {"seconds":1.5,"move":[13,-5,0],"scale":0.01}
  ],
  "magic":[{"what":"confetti","from":"nose","rate":30,"spread":120}]
}
```

Duration vai de 0.25 a 30 segundos e inclui todos os keys. O último key se mantém até o fim.
No impacto (padrão 0), as deformações entram e relaxam em 0.38 segundo, as partículas explodem por 0.35 segundo,
e estrelas opcionais giram em volta da cabeça. Use `model` com o nome de arquivo de um GLB rígido no lugar de `parts`
para animar um modelo. Um GLB com animação própria usa os keys embutidos nele. Os arquivos ficam ao lado do JSON.
Importe o JSON na galeria e clique na imagem dele em Efeitos.
Não há saída de áudio. O filtro de vídeo não mexe no áudio da câmera nem do microfone.

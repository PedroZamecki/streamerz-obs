# Pedidos

O vendor `streamerz` do obs-websocket 5, enviado com `CallVendorRequest`. Toda resposta a um pedido que não seja
`version` tem um `state`. Qualquer estado que não seja o de sucesso não mudou nada. Campos desconhecidos são ignorados
dos dois lados.

| Pedido | Desde | Campos | Resposta |
| --- | --- | --- | --- |
| `version` | 1 | | `version` (o número desta coluna), `build` (identifica a compilação exata), `release` (1.0.0 em diante), `profiling`, `links`, `adopt`, `view`, `textures` e `transitions` (3 em diante), `levels`, `verticalTransitions` e `films` (4 em diante) |
| `profile_begin` | 1 | | `token`, ou `state` e o que o `profile_read` responde |
| `profile_read` | 1 | `token` | `state`, `budgetMs`, `truncated`, `rows` |
| `scene_links` | 2 | `width`, `height` | `state`, `links` |
| `scene_link` | 2 | `sceneUuid`, `width`, `height`, `scene` | `state`, `scene` |
| `scene_adopt` | 2 | os mesmos | o mesmo, e se recusa a substituir uma ligação diferente |
| `view_open` | 3 | `sceneUuid`, `maxEdge`, `socket` (opcional) | `state`, `name`, `width`, `height`, `stride` e, para texturas, `slots`, `format`, `modifier`, `rowBytes`, `offset` |
| `view_close` | 3 | `name` | `state` |
| `aitum_refresh` | 3 | | `state`, `changed` |
| `transitions` | 3 | | `state`, `transitions` |
| `transition_set` | 3 | `name`, `kind`, `settings` | `state` e a transição |
| `transition_remove` | 3 | `name` | `state` |
| `levels_open` | 4 | `inputs`: `[{"uuid"}]`, de 1 a 64 | `state`, `name`, `count` |
| `vertical_transitions` | 4 | `width`, `height` | `state`, `transitions`, `current`, `scenes` |
| `vertical_transition_set` | 4 | `width`, `height`, `name`, `kind`, `settings`, `use` | o mesmo |
| `vertical_transition_remove` | 4 | `width`, `height`, `name` | o mesmo |
| `vertical_transition_scene` | 4 | `width`, `height`, `sceneUuid`, `name`, `ms` | o mesmo |

## Estados

| Estado | Significado |
| --- | --- |
| `ready` | Feito. Em `scene_link` e `scene_adopt`, o OBS guarda a ligação que voltou |
| `invalid` | Um campo falta ou está fora do intervalo |
| `unsupported` | Este OBS não tem telas (canvas) |
| `no_scene` | A cena não está na tela principal |
| `no_vertical` | Nenhuma cena com esse nome numa tela vertical desse tamanho |
| `conflict` | O `scene_adopt` achou uma ligação diferente e a manteve. A transição é de outro tipo, ou uma das do próprio OBS |
| `no_list` | O Aitum Vertical não tem lista de cenas, ou de transições, neste OBS |
| `no_canvas` | Nenhuma tela vertical desse tamanho |
| `no_input` | Nenhuma das entradas está lá, ou nenhuma tem som |
| `no_transition` | Nenhuma transição com esse nome, e nenhum `kind` para criar uma |
| `failed` | O OBS não aceitou a mudança |
| `busy`, `empty`, `expired` | Perfil: outra pessoa está medindo, nada foi medido, ou o token é antigo |
| `busy` | Há visões abertas demais, ou uma transição não pode ser removida ao vivo ou gravando |
| `expired` | A visão já fechou |

## Perfil

O `profile_begin` começa uma amostra e dá um `token`. Um segundo depois, o `profile_read` com ele devolve a amostra, uma vez.
Quando o próprio profiler do OBS já está aberto, o `profile_begin` responde `ready` com as leituras dele e sem token. Os tempos em `rows` são
em nanossegundos: `source`, `filter` (vazio para uma fonte), `tickNs`, `cpuNs` e `gpuNs` (0 quando o driver gráfico
não informa). O OBS tem um só conjunto de chaves de profiler, então uma amostra em andamento para outra pessoa responde `busy`. Uma
amostra que ninguém lê para sozinha depois de quatro segundos.

## Ligações de cena

O Aitum Vertical guarda uma ligação nas configurações da cena principal, como
`"canvas": [{"width": 1080, "height": 1920, "scene": "Vertical Game"}]`. Estes pedidos leem e escrevem exatamente
isso, na thread de interface do OBS, onde o Aitum também o faz.

- `scene_links` lista as cenas principais ligadas numa tela vertical daquele tamanho: `sceneUuid`, `sceneName` e
  `scene`, a vertical.
- `scene_link` define uma, ou a remove quando `scene` está vazio. Responde com a ligação que o OBS guarda agora. Ligações com
  telas de outros tamanhos são mantidas.
- Eles precisam de um OBS compilado com telas (31 ou mais novo); caso contrário, `links` e `adopt` são falsos em `version`.

## Visões

O `view_open` entrega a imagem de uma cena como o OBS a desenha, em qualquer tela, para um programa no mesmo computador. Ela é
desenhada na placa de vídeo com `maxEdge` pixels (32 a 1920) no lado maior e copiada para memória compartilhada:
`name` para o `shm_open` no Linux (só o mesmo usuário consegue abrir), ou para o `OpenFileMapping` no Windows.

| Posição | O quê |
| --- | --- |
| 0 | `uint32` mágico `0x57565A53`, largura, altura, passo da linha (stride) |
| 16 | `uint64` `want`, escrito pelo leitor |
| 24 | `uint64` `seq`, o número da imagem mais nova |
| 64 | duas imagens de `stride * height` bytes, BGRA. A imagem `seq` está na metade `seq % 2` |

Somar um a `want` pede uma imagem, pronta dois quadros depois. Nada é desenhado a menos que seja pedido. Um
leitor que pede de novo enquanto copia pode conferir `seq` depois: quando ele subiu mais de um, a cópia pode
misturar duas imagens. Depois de dois segundos sem pedidos, a cena não conta mais como exibida (uma fonte de navegador pode
parar), e depois de trinta a visão fecha e a memória dela some. No máximo seis visões ficam abertas.

Uma tela que mostra essa cena já tem a imagem dela: essa é copiada, e a cena não é desenhada de novo.

### Texturas

No Linux, uma imagem pode ficar na placa de vídeo, o que quase não custa nada ao OBS. O leitor escuta num socket Unix
próprio (mesmo usuário) e o informa em `socket`. Quando o driver consegue compartilhar texturas, a resposta tem
`slots` (3), e um byte chega no socket com essa quantidade de arquivos DMA-BUF (`SCM_RIGHTS`), um por slot. Todos são
descritos por `format` (fourcc do DRM), `modifier` (um texto decimal: precisa dos 64 bits), `rowBytes` e `offset`.
A imagem `seq` está no slot `seq % slots`, a memória leva só o cabeçalho acima, e `want` funciona igual. O slot
mostrado não é desenhado de novo antes de mais duas imagens serem pedidas.

Sem `slots` na resposta, as imagens estão na memória. Um leitor que não consegue abrir as texturas abre outra visão
sem `socket`. O OBS nunca espera pelo leitor, e só se conecta a um socket do usuário com que ele roda.

## Níveis

O `levels_open` entrega os níveis de som das entradas, como o próprio mixer do OBS os mostra, numa memória aberta por `name`
como a de uma visão:

| Posição | O quê |
| --- | --- |
| 0 | `uint32` mágico `0x4C565A53`, `count` |
| 16 | `uint64` `want`, escrito pelo leitor |
| 24 | `uint64` `beat`, que sobe um a cada segundo enquanto os medidores estão lá |
| 64 | `count` medidores de 32 bytes, na ordem pedida: `uint32` `seq` e quatro `float`, em decibéis: a magnitude do lado esquerdo e do direito, e depois os picos |

O OBS escreve um medidor cada vez que a entrada dele manda som, e `seq` sobe: um que fica parado é uma entrada que não manda
nada. Uma entrada que não está lá fica em menos infinito, assim como uma muda. O leitor soma um a `want` cada
vez que lê. Três segundos sem isso e os medidores somem, então não há nada para fechar. Quatro leitores no
máximo: um quinto toma o lugar do mais antigo. Um leitor cujo `beat` fica parado por três segundos os abre de novo.

## Transições

- `transitions` as lista: `name`, `uuid`, `kind`, `configurable` e `settings`.
- `transition_set` muda as configurações de uma, mantendo as que não foram enviadas, ou a adiciona quando `kind` é dado e o nome
  está livre. Um stinger é `obs_stinger_transition`, com as configurações do próprio OBS: `path`, `transition_point`, `tp_type`
  (0: milissegundos, 1: quadros), `preload`, `hw_decode`, `enable_monitoring`, `audio_fade_style`.
- A transição escolhida continua sendo a do streamer. Escolher uma, a duração dela e a transição própria de uma cena são do
  obs-websocket: `SetCurrentSceneTransition`, `SetCurrentSceneTransitionDuration`,
  `SetSceneSceneTransitionOverride`.
- O OBS não tem função para adicionar ou remover uma, então os próprios passos da janela dele são executados, sem os diálogos. Um OBS
  sem eles responde `unsupported`.

## Transições da tela vertical

O Aitum Vertical mantém uma lista de transições própria, que a tela dele usa em toda troca de cena.

- `vertical_transitions` as lista por `name`, qual está escolhida (`current`) e as cenas que têm uma
  própria (`scenes`: `sceneUuid`, `transition`, `ms`).
- `vertical_transition_set` adiciona uma, ou muda as configurações da que tem aquele nome. Sem `kind`, uma nova é
  igual à do próprio OBS com aquele nome e começa com as configurações dela: um stinger pode então ganhar um filme da altura da
  tela (`path`). Com `use`, ela passa a ser a escolhida; sem isso, a escolha continua.
- `vertical_transition_scene` dá a uma cena daquela tela uma transição própria (`ms` para as que têm um tempo), ou a tira
  quando `name` está vazio.
- `vertical_transition_remove` remove uma. `busy` ao vivo ou gravando.

## Listas do Aitum Vertical

O Aitum só fica sabendo de uma cena quando ele a cria, carrega ou perde. Depois de criar ou renomear uma na tela dele,
o `aitum_refresh` atualiza as listas: `changed` é quantas linhas mudaram.

## Filmes

A fonte `streamerz_film` (configuração `file`) toca um filme em loop, sem som. As imagens dele são guardadas do jeito
que as placas de vídeo as leem, então nada é decodificado: um Full HD usa cerca de 3% de um núcleo do processador, onde o mesmo
em vídeo H.264 usa 15%. Ele pode ser transparente. Enquanto escondido, fica parado e não lê nada. Um arquivo que
falta ou está quebrado deixa a última imagem, e é tentado de novo depois de 2 segundos, depois 4, até um minuto.

Todos os números são `uint32`, little-endian. O arquivo começa com 32 bytes:

| Posição | O quê |
| --- | --- |
| 0 | `SZFILM1` e um byte zero |
| 8 | `width` e `height`, de 1 a 8192 |
| 16 | `rate`, imagens por segundo, de 1 a 240 |
| 20 | `frames`, de 1 a 36000 |
| 24 | `planes`: 1, ou 2 quando é transparente |
| 28 | zero |

Depois vem o que muda em cada imagem, a primeira a partir do nada, e no fim o que transforma a última na
primeira. Ou seja, para cada plano, o número de sequências, e para cada sequência quantos blocos ficam como estão, quantos mudam
e esses blocos. Um bloco tem 4 por 4 pixels, da esquerda para a direita e de cima para baixo, com os últimos passando da borda.

- O primeiro plano tem 16 bytes por bloco, como o DXT5. O alfa é o brilho `(R + 2G + B) / 4`. O vermelho e o verde são
  `(R - B) / 2` e `(2G - R - B) / 4`, vezes 1 a 32, em torno de 16/31 e 32/63. O azul é esse número menos um, de 31.
  As cores são sRGB, já multiplicadas pelo quanto o pixel cobre.
- O segundo plano tem 8 bytes por bloco, como o alfa do DXT5: o quanto o pixel cobre.

## Filtros de rosto (módulo separado)

Vendor `streamerz-face`, pedido `filter`. Como funciona está em [FACE.md](FACE.pt-BR.md). Ele não abre câmera nenhuma por conta própria: trabalha sobre
uma câmera DirectShow, V4L2 ou PipeWire que já está no OBS. O OBS salva as camadas que ficam e as opções de rastreamento na coleção de cenas, na hora depois de cada mudança. Camadas com tempo e inscrições em eventos
valem só para esta sessão. A resposta de `looks` anuncia `standalone: true` nos módulos que aceitam isso. `maxFaces`
no status é o limite escolhido, enquanto `faces` conta os rostos vistos. Um filtro renomeado também funciona.

| op | campos | faz |
| --- | --- | --- |
| looks | | lista a galeria: `looks`, cada um com `id` e `group`. Com `look`, só aquele, e o `art` dele |
| save_design | name, design ou art ou model, on? | copia para a galeria do OBS e devolve `id` e `kind` |
| status | source | o que está em uso e como a câmera vai |
| watch | source | conta as imagens da câmera por 4 segundos, mesmo sem nada nela. Peça `status` depois de 2 |
| catch_up | source | descarta, uma vez, as imagens que esperam no OBS. A câmera continua com buffer ou não, como estava |
| set | source, layers, faces, events, quality | coloca estes no lugar de todos os outros |
| add | source, layers, quality | coloca estes também. Um com a mesma key toma o lugar |
| next | source, group? | passa pela galeria, sem mexer nas camadas com tempo |
| remove | source, key | tira um |
| off | source | tira todos e remove o filtro |
| check | layers | valida camadas sem abrir uma câmera nem mudar o filtro |
| preview | layers, turn, tilt, doing | uma imagem destes num manequim, nunca da câmera |
| try_on | source, layers, faces, name?, smoothing?, sway? | abre ou atualiza a visão privada da câmera na janela local |

Os dois arrays em `looks` incluem os desenhos importados. Essas entradas também têm um `name` para mostrar, um `id`
começando com `obs_` e `preview`, o caminho completo de um PNG pequeno do desenho num manequim, no
computador em que o OBS roda. Use o id como `look` numa camada ou como `effect` em `play`. O `why` opcional numa
lista pronta identifica uma pasta quebrada que foi pulada.

O evento de vendor `gallery` diz que um desenho entrou ou saiu, com `source` vazio. Peça `looks` de novo.

```json
{"op":"save_design","name":"Gold","model":"/home/me/Gold.glb","on":"eyes"}
```

Isso não precisa de fonte. Informe um caminho absoluto de um JSON local em `design`, um texto JSON em `art`
ou um caminho GLB absoluto em `model`. A posição padrão de um GLB é `eyes`. Os limites são 64 KiB de JSON
e 8 MiB por arquivo. Arquivos citados por um desenho JSON ficam ao lado dele. Um art inline pode usar
os recursos embutidos. A resposta para o exemplo é `{"state":"ready","id":"obs_gold","kind":"look"}`.
Um desenho com `effect.duration` devolve `kind: "effect"`. Um nome cujo id já está na galeria
atualiza aquele desenho e a prévia dele. Um desenho inválido, ou um visual com o id de um efeito ou o
contrário, devolve `invalid` e um motivo, e o desenho antigo fica como estava. Depois de uma resposta
perdida, o mesmo pedido pode ser enviado de novo. Remova as importações no painel do OBS.

Com `replaceGroup: true`, adicionar uma camada que fica tira as camadas que ficam do mesmo grupo.
Sem isso, o comportamento original, baseado em key, não muda.

Só a janela usa o `try_on`. Sem nome, ele abre uma única visão e devolve o `name` aleatório da memória
compartilhada e a `revision`. Com esse nome e a mesma câmera, ele substitui os visuais privados. Nenhuma imagem é
devolvida. A janela abre a memória e, no Linux, desvincula o nome dela antes de pedir o primeiro quadro.
O cabeçalho e dois slots BGRA seguem o formato de visão de cena, com uma marca de fechar no byte 32 e as
revisões dos dois slots nos bytes 40 e 48 (palavras de 64 bits alinhadas). Escrever 1 no byte 32 fecha a visão.
Depois de dois segundos sem um pedido, o OBS a libera mesmo que o leitor tenha travado. Nenhum filtro é adicionado à
fonte e a cópia não emite eventos. Cada imagem é do próprio OBS naquele momento, com o rosto achado nela, e é
colocada na memória no mesmo tique do OBS.

`source` é o nome da câmera no OBS. Uma camada:

| campo | | sem ele |
| --- | --- | --- |
| look | um id da galeria | é preciso um entre look, art, model, design, file e picture |
| art | um visual como texto ([LOOKS.md](LOOKS.pt-BR.md)) | |
| model | caminho local completo de um modelo glTF 2 binário (veja [LOOKS.md](LOOKS.pt-BR.md)) | ancorado nos olhos |
| design | caminho local absoluto de um arquivo JSON de visual, com o nome do arquivo | a key passa a ser o design |
| values | objeto com números ou cores que substituem variáveis em design ou art | os padrões do visual |
| file | o caminho completo de uma imagem neste computador, aberta pelo OBS | |
| picture | o nome de uma fonte de imagem no OBS | |
| on | para um model, file ou picture, o lugar no rosto | nose |
| key | para distinguir das outras, até 64 letras | o id do visual |
| size | porcentagem, de 10 a 300 | 100 |
| x, y | para a direita e para cima, em centésimos da largura entre os olhos, de -200 a 200 | 0 |
| angle | graus no sentido horário, de -180 a 180 | 0 |
| opacity | porcentagem, de 0 a 100 | 100 |
| color | 0xRRGGBB, para as partes que aceitam uma | como desenhado |
| seconds | sai sozinho, até 3600, também com o Streamerz fechado | 0, fica |

`faces` é quantos seguir, de 1 a 3. `events` soma o que avisar: 1 `mouth`, 2 `brows`, 4 `smile`, 8 `blink`,
16 `wink_left`, 32 `wink_right`, 64 `kiss`, 128 `found`, 256 `lost`. `faces` e `events` continuam como estão quando deixados de fora.

`quality` continua como está quando deixado de fora: `automatic` (o padrão), `lightest` (no máximo 10 análises por segundo), `fastest`
(toda imagem, e a câmera nunca é atrasada) ou `glued` (toda imagem, atrasada o quanto for preciso). Em todos menos o
`lightest`, um visual é desenhado na imagem em que a cabeça dele foi achada ([FACE.md](FACE.pt-BR.md)). `automatic` e `fastest` só podem
escorregar num computador lento demais para isso. Uma fonte que desenha as próprias imagens é mostrada duas depois no `glued`.

`set` e `add` também aceitam estes, que ficam até serem mudados ou o filtro sair:

- `maxDelayMs` (0 a 200, 70 no começo): o máximo que a câmera pode ser mostrada depois. Imagens inteiras do OBS, três no máximo.
  O `glued` pode levar três, diga o que isto disser.
- `smoothing` (0 a 100, 50 no começo).
- `sway` (falso no começo): o que pende de um visual, como orelhas e pompons, balança um instante atrás da cabeça.
- `micUuid`: o id do microfone que espera o mesmo tanto que a câmera, ou vazio para nenhum. As configurações dele não mudam.
- `catchUp`: true descarta sozinho as imagens que esperam quando a câmera fica 0.15 segundo para trás.

A resposta diz `quality`, o `rate` com que olha, `delayMs` (o quanto depois a câmera é mostrada agora) e `mic`: `on`,
`off`, ou `missing` quando não há tal microfone ou outra câmera está com ele. Um visual continua sem ele. `pictures` e `exact` contam as últimas imagens mostradas com um rosto e
em quantas delas o rosto foi achado naquela mesma imagem. Depois de um segundo contado, há
também `cameraFps` (imagens diferentes mostradas num segundo), `obsFps`, `ageMs` (o quanto estão atrasadas), `ageKnown` (falso quando
a câmera estava aberta antes de alguém contar, e só se sabe o que se somou desde então), `late` (imagens que o próprio OBS
atrasou naquele segundo). `caughtMs` é o que o último `catch_up` descartou.

`preview` não muda nada e não precisa de câmera. `turn` (-45 a 45) e `tilt` (-30 a 30) são graus, `doing` cita
expressões separadas por vírgulas (os nomes dos eventos). A resposta tem `size` e `rgb`: uma imagem quadrada com essa
quantidade de pontos por lado, três bytes cada, em Base64.

A resposta tem `state`:

| state | |
| --- | --- |
| ready | feito |
| retrying | a placa de vídeo ou o rastreador falhou. Ele tenta de novo sozinho, depois de 1 segundo a 1 minuto |
| invalid | nada foi mudado. `why` diz o que está errado |
| no_input | nenhuma câmera tem esse nome |
| conflict | a câmera tem um filtro de outra pessoa com o nosso nome |
| failed | o OBS não conseguiu adicionar o filtro |

E, menos em `looks` e `off`: `layers` (cada uma como foi pedida, com a `key` e `left` em segundos ou 0), `faces` vistos agora, `rate` em análises por
segundo e `workerUs`, o tempo de processador de uma análise.

Um evento é um evento de vendor com um campo, `source`, enviado quando uma expressão começa, um primeiro rosto é achado ou o último
é perdido. Nenhuma resposta ou evento leva imagem, ponto ou pontuação.

### Editar um visual

`{"op":"check","layers":[{"design":"/home/me/orbit/look.json","values":{"size":0.9,"ink":"#638aea"}}]}`
confere as mesmas camadas que `set`, `add`, `try_on` e `preview` usam. Não precisa de nome de câmera. Devolve
`ready` ou `invalid` com `why`. Ao salvar, envie `add` de novo com a mesma key para recarregar um desenho e os arquivos dele.
Use keys diferentes para vários desenhos. Os arquivos são locais do computador que roda o OBS.

### Usar sem o Streamerz

No OBS, abra os Filtros da câmera, adicione **Filtros faciais do Streamerz** e escolha um visual. Use **Add layer**
para combinar visuais, ou **Wear only this look** para recomeçar. Defina atalhos de alternar, próximo e anterior em Configurações,
Atalhos. Os filtros pertencem à câmera deles. Uma mudança feita pela conexão também pertence àquela coleção de cenas.

Conecte um cliente ao WebSocket autenticado do OBS. Numa ação do Stream Deck que envia pedidos crus do OBS,
escolha `CallVendorRequest` e use estes dados de pedido. Troque Camera pelo nome da fonte.

```json
{"vendorName":"streamerz-face","requestType":"filter","requestData":{"op":"add","source":"Camera","layers":[{"look":"cat","seconds":10}]}}
```

No Streamer.bot, adicione uma subação OBS Raw e envie este pedido.

```json
{"requestType":"CallVendorRequest","requestData":{"vendorName":"streamerz-face","requestType":"filter","requestData":{"op":"next","source":"Camera","group":"hats"}}}
```

Um script Python com obsws-python pode usar a mesma API. Leia a senha do seu ambiente.

```python
import os, obsws_python as obs
client = obs.ReqClient(host="localhost", port=4455, password=os.environ["OBS_PASSWORD"], timeout=5)
print(client.send("CallVendorRequest", dict(vendorName="streamerz-face", requestType="filter",
    requestData=dict(op="status", source="Camera")), raw=True)["responseData"])
```

### Tocar uma vez

A resposta de `looks` inclui `effects`, cada um com um `id`. Peça `{"op":"looks","effect":"bonk"}`
para receber o JSON dele em `art`. Um módulo mais antigo sem essa lista precisa de uma atualização e de reiniciar o OBS.

```json
{"op":"play","source":"Camera","effect":"bonk","size":100,"speed":100}
```

Informe o id de um efeito que vem junto ou foi importado, um caminho absoluto de arquivo `design` ou um texto JSON inline em `art`.
O tamanho vai de 10 a 300 por cento e a velocidade de 25 a 400 por cento. Um novo play substitui o efeito anterior.
Envie `{"op":"stop","source":"Camera"}` para encerrar só o efeito. Os keys de um efeito de uma vez nunca se repetem nem
voltam com a cena. Confira o status se uma resposta se perder. Enviar play de novo começa um efeito novo.

Use `check` ou `preview` com `requireEffect:true` e uma camada como `{"effect":"bonk"}`.
Defina `frameMs` para amostrar o movimento num momento específico. O padrão mostra o impacto.
Veja [Efeitos de uma vez](LOOKS.pt-BR.md#efeitos-de-uma-vez) para arquivos, modelos e quadros-chave.

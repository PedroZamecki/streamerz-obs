# Filtros de rosto

O `streamerz-face` é um módulo próprio. O módulo comum do Streamerz não sabe nada dele, e sem ele nada do que
vem a seguir está no computador. Como o Streamerz fala com ele está em [PROTOCOL.md](PROTOCOL.pt-BR.md), e como desenhar um
visual próprio está em [LOOKS.md](LOOKS.pt-BR.md).

## Usar no OBS

Abra **Galeria do Streamerz** no menu Painéis e clique num visual. Uma câmera sem os filtros os ganha
no primeiro visual. Para outro tipo de fonte, adicione **Filtros faciais do Streamerz** a ela como filtro de
efeito. **Abrir galeria** nas propriedades do filtro abre o mesmo painel. Escolha a fonte no topo.
Não é preciso nem o Streamerz nem uma conexão WebSocket.

- Em **Visuais**, clique numa imagem para usar. Clique de novo para tirar. As imagens destacadas e o
  menu **Camadas** mostram o que está em uso. Use o menu para remover uma camada mesmo quando uma busca esconde a imagem dela.
- Em **Efeitos**, clique para tocar uma vez. **Parar efeito** encerra a animação. **Limpar camadas** tira
  os visuais sem interromper o efeito.
- **Importar** aceita um visual JSON, um efeito JSON ou um modelo GLB. [Criar o seu](LOOKS.pt-BR.md#importar-no-obs)
  explica os arquivos. **Abrir pasta** mostra as cópias locais.
- Em Configurações do OBS, Atalhos, procure por Streamerz. Cada efeito tem um atalho próprio, os importados
  também: ele chega com a importação, sai quando o efeito é removido e mantém as teclas quando o efeito
  é importado de novo ou o OBS reinicia. Próximo e anterior incluem os visuais importados. O atalho
  de efeito personalizado toca o último efeito importado que você tocou pelo painel naquele filtro. Um atalho
  configurado com um arquivo numa versão anterior continua usando aquele arquivo até você escolher um efeito novo.

O painel fechado não guarda imagens, lista de fontes nem temporizador. Um painel aberto escuta as mudanças e acorda
uma vez quando uma camada com tempo expira. Importações e a leitura da galeria rodam na fila de trabalho do OBS. O OBS salva
só as camadas que ficam. Uma importação estragada é nomeada com o que há de errado, pode ser removida no mesmo menu
e não mexe nas outras. O que uma falha deixou de uma importação, atualização ou remoção é acertado quando
o OBS inicia de novo.

## Como funciona

1. O OBS desenha a câmera. Enquanto há um visual em uso e a câmera está na tela, a placa de vídeo recorta dela um quadrado
   de 256 pontos para cada rosto seguido, girado para os olhos ficarem nivelados. Até haver um rosto, ela faz em vez disso
   uma cópia pequena da imagem, com 128 pontos de largura, alternando entre o todo e uma parte.
2. Os modelos também rodam ali, como compute shaders do próprio OpenGL 4.3 ou Direct3D 11 do OBS: um para achar um
   rosto, só quando se procura um, um para os 478 pontos dele e um para as expressões, só quando algo espera uma. As
   imagens nunca saem da placa. O que volta são os números dos lugares que foram olhados, e nada mais
   (`face/compute.h`). O OBS só os espera dentro do limite abaixo.
3. Uma thread de baixa prioridade transforma esses números numa cabeça. Uma placa que não consegue (mais antiga que o
   OpenGL 4.3, ou um renderizador que não é placa nenhuma) devolve os recortes, e a mesma thread roda os modelos com o
   ncnn no processador.

   O modo Automático olha 30 vezes por segundo na placa, e 15 enquanto a cabeça está parada. No processador, chega a 60
   quando cabem, ou 30 com quatro threads ou menos. O Mais leve limita isso a 10. Nunca atrasar e Sempre exato usam cada
   imagem disponível, até 60. Nunca há mais de uma análise em andamento.
4. Uma cabeça pertence à imagem em que foi achada, nunca ao relógio: o OBS mostra uma imagem de webcam várias vezes,
   de forma desigual, e quando ela já é velha. Normalmente a resposta chega enquanto o OBS ainda desenha aquela mesma
   imagem, e nada atrasa. Quando passa a chegar sempre tarde, a câmera é mostrada uma imagem depois ([abaixo](#no-rosto-e-a-tempo)).
5. A placa desenha os visuais: pintura na pele, partes deformadas, formas sólidas com profundidade própria e, por fim, os efeitos.

O que está atrás de uma pessoa (`face/behind.h`) segue outro caminho. Uma cópia da imagem, de 256 por 144 pontos, passa por
um modelo que diz quanto de cada ponto é uma pessoa. Ele também roda como compute shaders, e a resposta fica na placa como
uma imagem usada na hora, na mesma imagem da câmera: o contorno nunca atrasa, nenhum número volta e
nenhuma thread espera por um. Ao longo do contorno, cada ponto vai junto com os vizinhos que têm a mesma cor, o que faz a
máscara pequena se ajustar à imagem grande. O modelo olha 30 vezes por segundo, 15 no Mais leve e 60 em Nunca atrasar e Sempre exato.

Nada sobre um rosto é salvo, registrado ou enviado. Imagens, pontos e pontuações ficam na memória e são sobrescritos pela
próxima análise. O que sai do módulo é o nome da câmera e uma palavra, como `smile`, e só quando pedido. Ninguém
é reconhecido, e nenhuma idade ou gênero é adivinhado. O `tests/test_face.py` lê o código-fonte para conferir tudo isso.

Sem nada em uso, ou com a câmera escondida, não há thread, modelo nem textura. O código de desenho fica com a
placa de vídeo desde o primeiro visual até o OBS fechar (cerca de 0,6 MB): o OBS vaza memória cada vez que ele é criado de novo.

## Quanto custa

Medido numa libobs isolada, com uma cabeça desenhada que se mexe como uma pessoa que fala, num Core i7-1355U de notebook com
a Iris Xe dele, enquanto outras compilações rodavam. Cada número é o que se soma à mesma câmera sem o filtro.

| | 1280x720 a 30 | 1920x1080 a 60 |
| --- | --- | --- |
| Processador, de todas as 12 threads, modelos na placa | 0.13 a 0.35% | 0.6% |
| o mesmo, modelos no processador | 1.2 a 1.8% | 1.2 a 3.5% |
| Tempo de GPU em cada imagem para os modelos | 5 ms com a placa no clock mais baixo, 2 ms no clock cheio, e 1.5 ms a mais para expressões | 3.3 ms |
| o mesmo, só o desenho: maquiagem | 0.24 ms | 0.56 ms |
| o mesmo, óculos escuros | 0.48 ms | 0.72 ms |
| o mesmo, coroa, maquiagem e corações juntos | 0.76 ms | 1.04 ms |
| Processador, só o fundo desfocado ou removido | 0.08% | 0.1% |
| Tempo de GPU em cada imagem para isso | 3.5 ms num clock baixo | 1.5 a 3.7 ms |
| Imagens atrasadas | 0 de 720 | 0 de 1440 |
| Memória, um visual (com a da placa) | 40 MiB | 46 a 66 MiB |
| Memória, os três juntos | 64 MiB | 88 MiB |
| Desenhado atrás da cabeça | cerca de 10 ms | cerca de 6 ms |

E no Windows 11 com Direct3D 11, num notebook com Ryzen 5 5500U e os gráficos dentro dele:

| | 1280x720 a 30 | 1920x1080 a 60 |
| --- | --- | --- |
| Processador, de todas as 12 threads, modelos na placa | 0.1% | 0.3 a 0.6% |
| o mesmo com expressões | 0.14% | |
| o mesmo, modelos no processador | 1.1 a 1.5% | 1.4 a 2.1% |
| Tempo de GPU em cada imagem para os modelos | 3 ms, e 0.5 ms a mais para expressões | 0.6 a 3 ms, conforme o clock da placa |
| o mesmo, só o desenho: maquiagem | 0.47 ms | 0.57 ms |
| o mesmo, óculos escuros | 0.60 ms | 0.61 ms |
| o mesmo, coroa, maquiagem e corações juntos | 0.91 ms | 0.96 ms |
| Imagens atrasadas | 0 de 960 | 0 de 1919 |
| Memória, um visual, e os três juntos | 16 a 21 e 31 MiB (29 e 44 no processador) | 15 e 31 MiB |

Com os modelos no processador, presos a quatro dos núcleos pequenos do mesmo computador, como num notebook de 4 threads:
cerca de 2.1 a 2.5% de 12 threads, o que é de 6 a 8% de quatro, 15 análises por segundo e nenhuma imagem atrasada. Quando
uma análise custa demais ou outros programas precisam do tempo, ele olha 15, 10 ou 5 vezes por segundo, e volta a mais quando pode.

Os pontos ficam de 2 a 3 pontos (numa imagem 720p) longe dos da cabeça desenhada (0.12 a 0.15 cm). A maior parte é do modelo: pontos
exatos entregues à nossa parte saem 0.3 fora quando parados e 2 quando se movem rápido. Girados 60 graus, ficam 9 fora, e com uma
mão sobre a boca, 12.

### Modelos na placa

O `face/plan.h` lê os mesmos arquivos do ncnn que a versão do processador e faz uma lista de tarefas com eles: uma convolução, a
soma depois dela e a ativação dela viram uma só. Os pesos são números de 16 bits, e os lugares na memória da placa são usados de novo
quando nada mais precisa do que está ali. O modelo de expressões é só matrizes, transpostas entre uma e outra. O `face/compute.glsl` é
um texto só para OpenGL e Direct3D. Todas as câmeras compartilham os programas e os pesos, que são criados na thread do rastreador
na primeira vez e vão embora com o último visual.

O modelo de pessoas é o segmentador de selfie do Google, paisagem. O `scripts/people_model.py` faz o mesmo tipo de tarefas a partir
do arquivo dele durante a compilação.

Quando o Windows perde a placa (uma atualização de driver, uma falha dela), tudo é criado de novo na nova.

## Compilar

Python 3.10, CMake e os três arquivos citados em [face-dependencies.cmake](../scripts/face-dependencies.cmake), que
confere o que eles contêm. Arquivos compactados que já estão na pasta, como `model.zip` e `ncnn.zip`, não são baixados de novo.

`python3 -P scripts/build-face.py` faz tudo. Uma versão de desenvolvimento do Streamerz o executa quando o botão Instalar é
clicado e ainda não há complemento. À mão, com os testes:

```sh
mkdir -p build/face && cd build/face
cmake -P ../../scripts/face-dependencies.cmake
python3 ../../scripts/build-face-runtime.py ncnn runtime
cd ../..
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DSTREAMERZ_FACE=ON -DSTREAMERZ_OBS_TEST=ON \
  -DSTREAMERZ_FACE_MODELS="$PWD/build/face/model" -Dncnn_DIR="$PWD/build/face/runtime/dist/lib/cmake/ncnn"
cmake --build build --parallel 4
```

No Windows, num PowerShell de desenvolvedor, adicione `-A x64 -DSTREAMERZ_OBS_SDK=ON` em vez de usar um SDK do OBS instalado, e
compile com `--config Release`.

## Testar

Não há câmera, janela nem imagem de uma pessoa em nenhum teste. O `tests/head.h` desenha uma cabeça cujos pontos são
conhecidos exatamente, para qualquer giro, tamanho, expressão, pele e luz.

```sh
xvfb-run -a ctest --test-dir build -j 4 --output-on-failure
```

| teste | o que ele prova |
| --- | --- |
| `tracking-test` | pose, tremor, atraso, expressões que não piscam, a redução de ritmo |
| `inference-test still` | 19 tipos de imagem (girada, escura, óculos, uma mão, longe) e 160 sem rosto |
| `inference-test moving` | uma cabeça em movimento, dois rostos, sair e voltar |
| `inference-test cost` | quanto custa uma análise |
| `face-test card` | os modelos na placa dizem o que o ncnn diz no processador: pontos até 0.02 px, expressões até 0.01 |
| `face-test people` | a pessoa e nada mais, e que o quarto nunca aparece: sem modelo, placa perdida, escondido e de volta |
| `face-test looks 1/3` | cada visual contra `tests/looks.png`, e que as deformações deixam o fundo quieto |
| `face-test library` | importar, prévia, usar, tocar, remover e recuperar de uma pasta incompleta |
| `face-test life` | desligado, escondido, pedidos ruins, falhas, eventos, tamanhos, fechar no meio de um visual |
| `face-test long` | a memória depois de milhares de imagens |
| `face-test latency 30 automatic 24` | a que distância um visual fica do rosto, numa câmera de 24 imagens por segundo e um OBS de 30 |
| `face-test clip drawn '{"op":"set","layers":[{"look":"cat"}]}'` | uma cabeça em movimento entrando como webcam: cada imagem tem o próprio rastreamento. Com `try_on`, o que a prévia da janela mostra |
| `face-test sync` | o som contra a imagem enquanto a câmera é segurada, que nada estala e que tirar um visual nunca pega uma imagem sendo desenhada |
| `face-test cameras` | dez minutos de uma câmera com engasgos, com buffer ou sem, com e sem o filtro |
| `face-test cameras hiccup` | ficar para trás, perceber e tirar o atraso à mão e sozinho |

O `scripts/on-card.sh CMD` roda um teste na placa de vídeo de verdade, num compositor sem tela (precisa do sway).

### Num OBS inteiro

A mesma compilação cria o `drawn-camera`, um plugin que adiciona ao OBS uma câmera com a cabeça desenhada (**Drawn head** na lista de
fontes). Ela balança, sorri, vai embora e volta, e nenhum dispositivo é aberto. O `dev/test-face-module.py BUILD` do Streamerz
sobe um OBS privado com ele e este módulo, e confere visuais, palavras, uma falha do OBS e o que fica para trás.

### Atraso do rastreamento

Use `scripts/on-card.sh build/face-test latency 60 glued`, ou troque 60 por 30 e glued por automatic, fastest
ou lightest. A cabeça desenhada fica parada com granulação e depois gira 37 graus para cada lado numa imagem de 960 por 540.
O teste compara o nariz usado pelo filtro com o nariz conhecido na imagem mostrada. Ele informa o
componente do erro ao longo da velocidade como atraso, a distância média e a de pico nos giros e o movimento por quadro parado.
O atraso da câmera no Sempre exato é contado à parte.

### Um filme seu como webcam

```sh
scripts/on-card.sh build/face-test clip FILM.mp4 TRUTH                       # finds the face in each picture, once
scripts/on-card.sh build/face-test clip FILM.mp4 TRUTH '{"op":"set","quality":"glued","layers":[{"look":"cat"}]}'
scripts/on-card.sh build/face-test clip FILM.mp4 TRUTH '{"op":"try_on","layers":[{"look":"cat"}]}' OUT.mp4
```

O filme toca no próprio ritmo por uma fonte de câmera do OBS, com a irregularidade de uma webcam. Cada imagem que
sai é comparada com onde o rosto está naquela mesma imagem. Ele diz quantas tinham rastreamento próprio, a que distância
um visual fica para trás em ms e em pontos, e com OUT grava o que saiu. Precisa do ffmpeg. Nada mais do filme é guardado,
e um filme de uma pessoa não entra em repositório nenhum: os testes usam uma cabeça desenhada.

### Benchmark de um minuto

```sh
scripts/on-card.sh build/face-test bench                              # Linux
```
```powershell
cd "C:\Program Files\obs-studio\bin\64bit"                            # Windows: OBS's own files are used
& "C:\path\to\face-test.exe" bench
```

Ele mede a câmera sozinha e depois quatro conjuntos de visuais. `bench 1920 1080 60 8 crown,natural` escolhe o tamanho, a taxa, os
segundos para cada um e os visuais. *graphics* é o tempo da placa para a câmera e o filtro em uma imagem, *late* o que o
OBS não conseguiu desenhar a tempo, *behind* quanto depois da cabeça o desenho chega.

Com `STREAMERZ_FACE_NO_CARD=1` os modelos rodam no processador, para comparar os dois.

### Imagens e um filme

```sh
scripts/on-card.sh scripts/face-gallery.sh OUT build/face-test
```

Depois de uma mudança de arte intencional, copie `OUT/looks.png` para `tests/looks.png`.

A galeria e o editor do Streamerz mostram os visuais num manequim sem rosto próprio (`face/dummy.h`), da
[Universal Animation Library](https://quaternius.com/packs/universalanimationlibrary.html) de Quaternius, que é CC0. Sabe-se onde ficam
os pontos de um rosto nele, então nada é rastreado e nenhuma pessoa é procurada. Ele ganha dois olhos e uma boca só para um
visual que os muda ou espera uma expressão. `python3 scripts/dummy_model.py UAL1_Standard.glb` cria o
`face/dummy.bin` a partir do download gratuito.

A galeria tem uma imagem pequena de cada visual. Depois de uma mudança assim, ou com um visual novo, gere-as de novo:

```sh
scripts/on-card.sh scripts/face-previews.sh ../streamerz/assets/faces build/face-test
scripts/on-card.sh build/face-test thumbnails face/thumbnails.png
```

O segundo comando desenha a folha do OBS na ordem da galeria, incluindo cada efeito no impacto. Faça commit
da folha junto com os desenhos. As duas compilações com SDK embutem a folha e as traduções do OBS de `face/locale`
no módulo. O próprio SDK de lançamento não tem renderizador.

## Licenças

O módulo é GPL-3.0 ou posterior, como o GPL-2.0 ou posterior deste projeto permite, porque os modelos são Apache-2.0. O ncnn é
BSD-3-Clause. Os modelos são o Face Landmarker do MediaPipe, do Google (o detector, os pontos, as expressões e a
malha do rosto) e o Selfie Segmenter. Eles são convertidos na compilação por `scripts/face_model.py` e
`scripts/people_model.py`, que usam só o próprio Python. Nenhum modelo está neste repositório. Os visuais são desenhados aqui.

### Comparação local anterior de rastreamento (entrada síncrona)

Com uma cabeça desenhada numa Intel Iris Xe, cada execução de 8.5 segundos mediu o nariz em relação à imagem da
câmera mostrada. Na época, o Sempre exato (glued) somava dois quadros de atraso de vídeo (67 ms a 30 fps e 33 ms a 60 fps). Os outros modos não somavam nada.
A rampa inicial e os períodos parados afetam a taxa observada. O erro de pico inclui as partidas bruscas.

| fps | Modo | Atualizações/s | Atrás (ms) | Giro médio (px) | Pico (px) | Parado (px) | Perdidas |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 30 | automatic, no processador | 17.9 | 20.6 | 7.25 | 35.46 | 0.49 | 0 |
| 30 | automatic | 30.0 | 14.9 | 5.61 | 24.13 | 0.42 | 0 |
| 30 | fastest | 30.0 | 14.9 | 5.63 | 24.12 | 0.42 | 0 |
| 30 | glued | 30.0 | 2.5 | 1.49 | 3.25 | 0.16 | 0 |
| 60 | automatic, no processador | 21.9 | 10.7 | 4.06 | 29.78 | 0.17 | 0 |
| 60 | automatic | 30.0 | 8.9 | 3.60 | 18.42 | 0.13 | 0 |
| 60 | fastest | 60.0 | 8.8 | 3.70 | 12.35 | 0.12 | 0 |
| 60 | glued | 60.0 | 3.3 | 1.88 | 3.77 | 0.07 | 0 |

### Visuais editáveis

Na mesma Iris Xe, com os modelos na placa, `face-test bench 1920 1080 60 5 shades noir` mediu
a câmera sozinha em 0.245 ms antes e 0.258 ms depois. Com óculos escuros levou 5.632 e 5.881 ms,
e com noir 0.849 e 0.881 ms. O uso do processador, incluindo a câmera, foi de 0.89% e 0.76% com óculos escuros,
0.32% e 0.33% com noir. Nenhum quadro atrasado em nenhuma das execuções. Estas amostras curtas não comprovam um ganho.
Uma folha sem uso não tem textura. A passada de cor personalizada usa uma técnica separada só enquanto selecionada.

### Seis exemplos editáveis

O retrato de estúdio é só para prévias e renderizações do autor. Os testes de rastreamento continuam com a cabeça original.
Na Iris Xe em 1080p60, quatro segundos de óculos escuros antes e depois da mudança do retrato levaram 5.704 e
5.847 ms na placa, incluindo a câmera. O uso do processador variou de 0.30% a 0.81% de 12 threads.
O renderizador de retratos não roda num filtro ao vivo.

O mesmo benchmark, com três segundos por exemplo e a câmera sozinha subtraída, deu estes resultados.
Use `scripts/on-card.sh build/face-test bench 1920 1080 60 3 @face/looks/lynx.json` e acrescente mais caminhos
de pasta com o mesmo prefixo. Cada amostra teve 0 quadros atrasados em 180. São medidas locais curtas.

| Desenho | CPU, todas as threads | GPU por quadro |
| --- | --- | --- |
| Lynx | 0.51% | 5.619 ms |
| Brass | 0.56% | 5.546 ms |
| Veil | 0.39% | 5.291 ms |
| Petal | 0.41% | 5.142 ms |
| Corona | 0.49% | 5.630 ms |
| Ember | 0.09% | 0.724 ms |

## No rosto, e a tempo

Uma webcam entrega as imagens quando quer, e o OBS mostra a que escolheu, muitas vezes duas vezes. O `filter_video` é onde o OBS
diz qual é. Ali ela só é lida: `obs_source_get_frame` tiraria a imagem da câmera.

O `face/pace.h` decide como uma cabeça e a imagem dela se juntam:

- Uma imagem só é mostrada com o rosto achado nela. Em todos os modos menos o Mais leve, toda imagem é olhada quando os
  modelos estão na placa. No processador, toda imagem é olhada em Sempre exato e Nunca atrasar, e no Automático quando dá conta.
- A resposta sobre uma imagem nova é esperada, e o visual é desenhado naquela mesma imagem. A espera pela placa e pelo
  trabalhador tem um limite somado: meia imagem, ou 60% do tempo que o OBS dá para ela, o que acabar primeiro. Enquanto isso,
  a thread de gráficos dorme.
- Quando uma resposta atrasa mesmo assim, a última imagem que tem uma fica na tela: até 3 imagens, 1 no Nunca atrasar e 8 no
  Sempre exato. Uma câmera que repete uma imagem é difícil de notar. Um visual que sai do rosto, não.
- Quando seis respostas seguidas atrasam demais, ou mais de um terço delas por mais tempo, a câmera é mostrada uma imagem
  depois, e a cabeça dela já está lá. Mais uma quando cerca de uma em dez ainda atrasa: o som espera o mesmo tanto, então
  não custa nada além de uma engasgada a menos. O maior atraso é o limite, e três imagens no Sempre exato. Uma imagem em 6 ainda
  confere se a espera voltaria a bastar. Depois de 10 boas, o atraso acaba, e cada vez que ele precisa voltar, dura o dobro.
- Só quando tudo isso não basta, ou o Mais leve é escolhido, a cabeça é levada adiante a partir da última resposta.
- O que pende de um visual se move com a cabeça também, a menos que `sway` esteja ligado.
- Depois do último visual, o atraso fica por um minuto, para que visuais que vêm e vão não movam a câmera toda vez.

A prévia na janela do Streamerz segue o mesmo caminho (`face/try_on.h`). Ela pega a imagem do OBS, espera a resposta dela e
a copia no mesmo tique.

Um filme de uma pessoa que mexe a cabeça o mais rápido que consegue (30 imagens por segundo em 720p, até 32 pontos de uma para a
outra), tocado como webcam na Iris Xe. O visual contra o rosto na mesma imagem:

| | antes | agora |
| --- | --- | --- |
| A prévia na janela | 19 a 40 ms atrás, 74 a 125 px no pior caso, 22 a 25 imagens/s | 0.4 a 0.5 ms, 6 px, 30 imagens/s |
| Na live | 0.7 ms, 7.3 px no pior caso | 0.4 ms, 5.4 px |
| Na live, `fastest` com a placa ocupada | 302 de 317 imagens sem rastreamento próprio, 24 px | nenhuma |
| Na live, `automatic` só no processador | 305 de 316, 20 px | 5 de 317, no começo |

O trabalho do processador é o mesmo de antes: 2.2 segundos para um teste de 9.3, e 2.3 agora.

O atraso é sempre de imagens inteiras do OBS, então é o mesmo, por mais irregulares que sejam as da câmera. O microfone espera
exatamente o mesmo (`face/microphone.h`): um filtro pequeno guarda as últimas amostras dele e as entrega depois. Mudar os tempos
do som em vez disso não adianta nada: a libobs suaviza o que está abaixo de 70 ms. O ajuste de sincronia do próprio microfone nunca é
tocado, pois o OBS o salva e uma falha o deixaria errado. Um atraso novo entra gradualmente em 20 ms. O filtro se remove
quando a câmera o solta, e também quando uma falha o deixou numa coleção de cenas.

Uma cabeça desenhada gira 37 graus para cada lado em 640 por 480, com granulação, desfoque, tremor e imagens que chegam em rajadas, num
OBS de 30 imagens por segundo. O nariz contra a cabeça na imagem mostrada, na Iris Xe:

| A câmera entrega | antes | `automatic` agora | `glued` agora |
| --- | --- | --- | --- |
| 30 por segundo | 10.8 px | 1.4 px | 1.4 px |
| 24 por segundo | 8.9 px | 1.3 px | 1.3 px |
| 20 por segundo | 10.6 px | 1.4 px | 1.4 px |
| 15 por segundo | 15.2 px | 1.3 a 1.8 px | 1.3 px |

Isso é no meio de um giro rápido. Nenhuma imagem atrasou em nenhum deles. A maioria das execuções não segurou nada. Ao lado de uma compilação que
tomava o processador inteiro, algumas seguraram a câmera por uma imagem, e uma por duas. O `fastest`, que nunca
atrasa: 1.3 px a 30 por segundo. O `lightest` olha dez vezes por segundo e escorrega como antes: 10.8 px. No Streamerz, estes
modos se chamam Automático, Sempre exato, Nunca atrasar e Mais leve.

O som contra a imagem (`face-test sync`, uma câmera que pisca quando o microfone apita, os dois medidos onde o
OBS os entrega a um codificador):

| A câmera é segurada | o som andou, com os tempos mudados | o som andou, com este filtro |
| --- | --- | --- |
| 0 ms | 0.0 ms | 0.0 ms |
| 33 ms | 33.3 ms cedo demais | 0.0 ms |
| 67 ms | | 0.0 ms |

O teste também manda um pulso pelos dois canais através de blocos de 1024 amostras. Em 48 kHz e 30 imagens por segundo,
ele precisa sair exatamente 1600 amostras depois para uma imagem, 3200 para duas e na hora quando o atraso termina.
O buffer do mixer é fixo nesta comparação. Execute `face-test sync dynamic` para incluir o crescimento do buffer do próprio OBS.
Um bloco a mais ali desloca a saída em 21.3 ms. O Streamerz deixa as configurações do mixer como estão.

### Numa gravação de um OBS inteiro

O `dev/face-sync.py FOLDER` do Streamerz responde como um espectador veria. Um OBS de verdade, com as próprias fontes de webcam
e microfone no Linux, grava uma cabeça desenhada cuja boca abre e cujo canto pisca a cada segundo cheio, enquanto o
microfone apita. Enquanto isso, o Streamerz coloca e tira o visual. A gravação é então desmontada: quando cada piscada é
vista e cada apito ouvido, na faixa do microfone e na do jogo. A webcam de mentira substitui a libv4l2
(`tests/webcam.cpp`), e o servidor de som, a tela e o perfil são do próprio teste. No Windows, um plugin entrega
os dois (`tests/drawn-camera.cpp`).

No Linux com um i7-1355U e Iris Xe, cerca de 50 apitos em cada gravação:

| Rastreamento em | OBS | Câmera | Câmera segurada | A voz esperou | A voz em relação aos lábios |
| --- | --- | --- | --- | --- | --- |
| a placa | 30 por segundo | 30 e 24 | 0 | 0.00 ms | 0.00 ms |
| a placa | 60 | 30 | 0 | 0.00 ms | 0.00 ms |
| o processador | 30 | 30 | 0 | 0.00 ms | 0.00 ms |
| o processador, com o OBS também desenhado por ele | 60 | 30 | 50 ms | 50.00 ms | 0.00 ms |

E no Windows 11 com um Ryzen 5 5500U, gráficos Radeon e OBS 32.1.2, rastreando na placa e no processador, com o OBS a
30 e a 60: nada segurado, 0.00 ms em todas as partes das quatro gravações. Com seis processos queimando o processador
ao lado, imagens isoladas chegaram um passo (17 ms) atrasadas e a voz continuou sem se descolar dos lábios.

Isso sem visual, no Automático, no Sempre exato e depois de tirá-lo; nada estalou. Enquanto um atraso começa ou
termina, por um ou dois segundos, uma única imagem pode ficar um passo (17 ou 33 ms) atrasada. Quando um computador não tem mais nada de folga,
o OBS descarta imagens por conta própria, e então o som dele se separa da imagem de vez, sem filtro nenhum: 116 ms numa execução.

Com `--shake` ele muda o filtro centenas de vezes em 50 segundos, a qualquer momento. Isso achou uma falha do OBS: a libobs
esquece a câmera de um filtro no momento em que ele é removido, mesmo enquanto o filtro desenha. Agora um pedido o remove entre duas
imagens, e o `face-test sync` faz isso cem vezes.

O atraso próprio de uma webcam (muitas estão de 30 a 100 ms atrasadas) não pode ser visto daqui. O **Sync Offset** do microfone no OBS é
a configuração para isso, e o filtro soma a ela.

## Uma câmera que fica lenta

Duas causas foram achadas, e nenhuma é o filtro:

- Num quarto escuro, uma webcam pode tirar menos fotos, para ter mais luz em cada uma. O driver do Linux liga isso sozinho
  (`exposure_dynamic_framerate`). Só o driver pode desligar: isso está no Streamerz, não aqui.
- O OBS toca as imagens de uma câmera com buffer, como elas vêm por padrão, pelos tempos delas. Depois de um engasgo de
  0.4 segundos, ele mostra a câmera 0.47 segundos atrasada, enquanto a câmera ficar aberta, com e sem este filtro.
  Esconder a câmera ou desligá-la e ligá-la não muda nada. Dez minutos com um engasgo a cada 30 segundos:

| Câmera | atraso no começo | atraso depois de dez minutos |
| --- | --- | --- |
| com buffer, sem filtro | menos de 70 ms | 466 ms |
| com buffer, com um visual | menos de 70 ms | 466 ms |
| sem buffer, sem filtro | menos de 70 ms | 33 ms |
| sem buffer, com um visual | menos de 70 ms | 33 ms |

O `face/watch.h` conta as imagens e vê quanto elas ficam para trás, no próprio tique do OBS. Tirar o atraso deixa a câmera
sem buffer por uma imagem, o que descarta tudo o que espera, e depois volta a ter buffer como antes: as imagens continuam regulares e nada
é salvo. Muitas câmeras contam desde que foram abertas, então não dá para saber o quanto estavam atrasadas antes de alguém olhar:
a resposta diz isso (`ageKnown`), e tirar o atraso informa quanto foi descartado.

### No Windows, sem uma câmera

Compile com `-DSTREAMERZ_OBS_TEST=ON` como acima, depois ponha o `face-test.exe` numa pasta própria ao lado das pastas `bin` e
`data` de um OBS descompactado. Ele usa só a libobs e o Direct3D 11: o programa do OBS nunca abre, e nenhuma câmera,
perfil ou microfone é aberto.

```powershell
$kit = "C:\Tests\StreamerzTiming"
$env:APPDATA = "$kit\profile"
$env:LOCALAPPDATA = "$kit\local"
$env:USERPROFILE = "$kit\home"
New-Item -ItemType Directory -Force $env:APPDATA,$env:LOCALAPPDATA,$env:USERPROFILE | Out-Null
Set-Location "$kit\bin\64bit"
$env:PATH = "$PWD;$env:PATH"
foreach ($mode in "automatic","fastest","glued") {
  foreach ($rate in 30,24,20,15) {
    & "$kit\face-test.exe" latency 30 $mode $rate
    if ($LASTEXITCODE) { throw "Latency test failed" }
  }
}
foreach ($part in "sync","cameras","life") {
  & "$kit\face-test.exe" $part
  if ($LASTEXITCODE) { throw "$part failed" }
}
& "$kit\face-test.exe" cameras hiccup
if ($LASTEXITCODE) { throw "Hiccup test failed" }
& "$kit\face-test.exe" bench 640 480 30 5 cat
if ($LASTEXITCODE) { throw "Benchmark failed" }
```

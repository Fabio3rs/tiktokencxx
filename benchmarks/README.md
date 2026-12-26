# Benchmark de codificação ordinária

O programa compara `encode_ordinary` do tiktoken para Python e do tiktokencxx.
Cada processo usa uma thread. O corpus [enwik9](https://mattmahoney.net/dc/textdata.html)
contém 1.000.000.000 bytes de XML da Wikipédia. A OpenAI não identifica o corpus
de 1 GB do [benchmark original](https://github.com/openai/tiktoken/blob/main/scripts/benchmark.py),
que mede `encode_ordinary_batch` com vários documentos.

## Reprodução

A partir da raiz do projeto, com o arquivo descompactado em
`.work/benchmarks/enwik9` e o tiktoken 0.14.0 disponível no Python:

```sh
cmake -S . -B build/bench -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DTIKTOKENCXX_BUILD_BENCHMARK=ON
cmake --build build/bench --target tiktokencxx_bench
python3.11 benchmarks/enwik.py build/bench/tiktokencxx_bench \
  .work/benchmarks/enwik9 build/vocab
```

Por padrão, são executados `gpt2`, `cl100k_base` e `o200k_base`, em sequência.
Para selecionar um ou mais encodings, passe seus nomes após o diretório de vocabulários.
O programa aceita outros arquivos UTF-8. Use `--temp DIRETORIO` para escolher onde
armazenar os IDs temporários (cerca de 1 GB por processo no enwik9).

O C++ lê os arquivos originais ou o cache do Python. Para GPT-2, o C++ exige
`r50k_base.tiktoken` ou sua entrada de cache. O Python usa os arquivos próprios
do GPT-2 e pode baixar entradas ausentes. O script usa o diretório de vocabulários
como cache do Python se `TIKTOKEN_CACHE_DIR` não estiver definida.

## Medição

- Cada documento tem 1.000.000 de bytes, estendidos até o próximo fim de linha
  quando necessário. O último documento pode ser menor. Nenhum byte é descartado.
  O BPE reinicia em cada documento, por isso o total de tokens pode ser diferente
  da codificação do arquivo inteiro em uma única chamada.
- O relógio monotônico mede apenas a chamada de codificação, incluindo a criação
  da lista ou vetor de IDs. A carga do vocabulário, o aquecimento, a leitura,
  a conversão inicial de bytes em texto Python, a comparação e a liberação
  dos resultados ficam fora do tempo medido.
- O Python grava o tamanho de cada documento e os IDs em um arquivo temporário.
  O C++ lê o mesmo intervalo do corpus e compara todos os IDs em ordem.
  O processo falha na primeira divergência.
- A vazão em MB/s usa 1 MB = 1.000.000 bytes. Para medições mais estáveis,
  repita em máquina ociosa com afinidade de CPU fixa e compare as medianas.

## Primeira medição no enwik9

Ryzen 9 5900X, Clang 23.1.2 em Release (`-O3 -DNDEBUG`), PCRE2 10.42 sem JIT,
Python 3.11 e tiktoken 0.14.0. Uma passagem por implementação, com 1.000 documentos
e MD5 do arquivo original `e206c3450ac99950df65bf70ef61a12d`.

Os três pares foram executados simultaneamente, com afinidade por CPU lógica
(3 para GPT-2, 7 para CL100K, 10 para O200K). Cada par executou Python e depois
C++ na mesma CPU. Os núcleos físicos são distintos, mas há recursos compartilhados.
As medições servem como referência inicial local e podem variar com a carga da máquina.

| Encoding | IDs comparados | Python (s) | C++ (s) | Python (MB/s) | C++ (MB/s) | Tempo C++ / Python |
|---|---:|---:|---:|---:|---:|---:|
| gpt2 | 312.043.859 | 64,804 | 186,562 | 15,431 | 5,360 | 2,88× |
| cl100k_base | 273.662.700 | 69,393 | 318,628 | 14,411 | 3,138 | 4,59× |
| o200k_base | 270.617.458 | 48,850 | 369,323 | 20,471 | 2,708 | 7,56× |

Todos os 856.324.017 IDs coincidiram em ordem com a referência.

### Fragmentos longos

A partir do deslocamento 900.894.265 (base zero), o enwik9 contém 51.648 espaços
ASCII seguidos. Os últimos 100 documentos consumiram 142,458 s em CL100K e
153,439 s em O200K no C++. Esses tempos incluem todo o texto dos 100 documentos.

Um ensaio adicional com arquivos formados apenas por espaços, em outro núcleo
durante a parte final do teste, mostrou o seguinte comportamento.

| Espaços | CL100K C++ (s) | O200K C++ (s) |
|---:|---:|---:|
| 4.096 | 0,781 | 0,816 |
| 8.192 | 3,076 | 3,261 |
| 16.384 | 12,276 | 13,108 |

O tempo aproximadamente quadruplica a cada duplicação do tamanho, consistente
com a busca quadrática de pares em `encode_single_piece`. Para testar uma
implementação com fila de prioridade, convém manter essas entradas na comparação
e preservar o desempate pela posição mais à esquerda.

## Medição após as otimizações

O mesmo enwik9 foi dividido nos mesmos 1.000 documentos. Cada executável
comparou os 856.324.017 IDs em ordem com os arquivos de referência gerados
pelo tiktoken 0.14.0. Não houve divergências. Foram mantidos os três núcleos
da medição inicial, uma thread por encoding, Release e `-O3 -DNDEBUG`.
Os dois compiladores foram medidos em rodadas separadas. Cada célula representa
uma passagem. As pequenas diferenças entre compiladores podem refletir ruído.

| Encoding | Clang 23 inicial | Clang 23 otimizado | GCC 14.2 otimizado | Ganho no Clang |
|---|---:|---:|---:|---:|
| gpt2 | 5,36 MB/s | 64,93 MB/s | 64,27 MB/s | 12,11× |
| cl100k_base | 3,14 MB/s | 63,16 MB/s | 61,09 MB/s | 20,12× |
| o200k_base | 2,71 MB/s | 55,40 MB/s | 56,34 MB/s | 20,46× |

A tabela usa o vocabulário original. Uma rodada adicional com GCC 14 e os
vocabulários binários também confirmou todos os IDs. O teste isolado com
16.384 espaços caiu de 12,28 s e 13,11 s no Clang inicial para 3,05 ms e
2,76 ms no GCC 14 otimizado em CL100K e O200K, respectivamente.

### Experimentos nos primeiros dez documentos

Medições exploratórias com Clang 23 em MB/s sobre 10.001.120 bytes.
Cada linha acrescenta uma mudança à anterior, antes da compactação dos
dados de decodificação. A variante AVX2 foi descartada após esta comparação.

| Variante | GPT-2 | CL100K | O200K |
|---|---:|---:|---:|
| BPE otimizado, PCRE2 interpretado | 27,76 | 24,82 | 15,01 |
| PCRE2 JIT | 43,99 | 41,33 | 38,31 |
| Scanner ASCII escalar | 58,03 | 52,07 | 47,77 |
| Máscaras AVX2 para letras | 57,01 | 49,17 | 45,48 |

### Abertura do encoding

Mediana de sete chamadas a `get_encoding` em processos separados, com cache
de arquivos aquecido, GCC 14.2 e afinidade na CPU 3. A abertura inclui a
verificação de SHA-256, a montagem dos índices e a compilação do padrão.

| Encoding | Original | Binário |
|---|---:|---:|
| gpt2 | 6,82 ms | 4,48 ms |
| cl100k_base | 13,26 ms | 9,13 ms |
| o200k_base | 25,90 ms | 15,24 ms |

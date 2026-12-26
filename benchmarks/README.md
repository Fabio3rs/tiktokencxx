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

## Perfil de CPU e otimização guiada por perfil

O [roteiro de profiling](profile.sh) usa Clang, llvm-profdata e llvm-cov da mesma
versão, CMake, Ninja, Python com tiktoken 0.14.0 e, opcionalmente, perf no Linux.
Na raiz do projeto, com o cache do Python e os originais em `build/vocab`:

```sh
PERF_BIN=/usr/lib/linux-tools/6.14.0-37-generic/perf \
  CPU=3 PYTHON=python3.11 bash benchmarks/profile.sh
```

Ajuste `CPU` para uma CPU lógica disponível ou omita a variável para dispensar
a afinidade. Use `USE_PERF=0` se os contadores não estiverem disponíveis.
`CXX`, `LLVM_PROFDATA` e `LLVM_COV` permitem selecionar outras instalações.
O roteiro grava os resultados em `OUT` (padrão `build/profiling`) e os dados em
`DATA` (padrão `$OUT/data`). Reserve cerca de 600 MB. Use `REUSE_DATA=1` apenas
para repetir com os mesmos arquivos de referência já gerados.
Os arquivos `.stat` e `.cache` guardam contadores de hardware, `.report` guarda
amostras de ciclos, `.cov` contém contagens de execução e `timing.log` guarda
as rodadas de tempo. Em caso de erro do perf, consulte `<encoding>.perf.log`.

### Método

O [gerador](profile_data.py) preserva os blocos do benchmark, numerados a partir
de zero. O treino do PGO usa os 20 blocos com índice módulo 50 igual a 1
(20.004.503 bytes). A medição usa os 100 blocos com índice múltiplo de 10
(100.020.764 bytes), incluindo o bloco 900 com a sequência longa de espaços.
Os conjuntos são disjuntos. Cada execução verifica a sequência completa de IDs.

A instrumentação do LLVM conta execuções. Apenas os perfis de treino dos três
encodings alimentam o PGO. O linker estático omite a unidade de decodificação
neste benchmark, por isso o build PGO permite o aviso de perfil ausente para
essa unidade. As medições de vazão usam binários sem instrumentação.
O perf recebe comandos por FIFOs com confirmação, com os eventos inicialmente
desativados. Os intervalos incluem a chamada a `encode_ordinary` e o pequeno
custo dos marcadores. Ficam de fora a abertura do vocabulário, a leitura dos
documentos e a verificação dos IDs.

### Resultados no Ryzen 9 5900X

Clang 23.1.2, Release, CPU lógica 3, PCRE2 JIT e scanner ASCII ligados.
Os contadores foram coletados via NativeLab com perf 6.14.11, em espaço de
usuário. Os eventos de cache foram medidos em uma passagem separada para evitar
multiplexação. As taxas de cache são dos eventos genéricos do perf e não
identificam uma camada específica da hierarquia.

| Encoding | Ciclos/byte | Instruções/ciclo | Desvios mal previstos | Falhas de cache / referências |
|---|---:|---:|---:|---:|
| gpt2 | 68,2 | 2,50 | 2,37% | 18,21% |
| cl100k_base | 69,5 | 2,42 | 2,51% | 20,29% |
| o200k_base | 80,6 | 2,33 | 2,25% | 19,03% |

Amostragem com `cycles:u` a 3.997 Hz, de 5.990 a 7.165 amostras por encoding,
sem perdas reportadas. Percentuais exclusivos agrupados por símbolo. O grupo
de consultas soma `Index::lookup`, `std::_Hash_bytes` e `memcmp`. Esses símbolos
também podem atender outros chamadores. A atribuição a funções inline depende
das decisões do compilador.

| Encoding | BPE curto | Consultas, hash e comparação | Scanner ASCII | PCRE2 e código JIT |
|---|---:|---:|---:|---:|
| gpt2 | 22,9% | 36,8% | 6,9% | 27,2% |
| cl100k_base | 25,5% | 37,2% | 5,6% | 26,6% |
| o200k_base | 23,9% | 36,9% | 5,3% | 28,5% |

No CL100K, o LLVM contou 23.302.925 fragmentos, incluindo o aquecimento.
20.411.924 eram tokens inteiros, 2.890.946 usaram o BPE curto e apenas
55 usaram a fila de prioridade. A atualização dos pares vizinhos no caminho
curto gerou 19.159.945 consultas e a emissão final gerou outras 7.029.387.

### Comparação de variantes

Medianas de cinco rodadas em MB/s, uma thread, alternando a ordem das
variantes. As três conferiram 85.944.029 IDs por rodada no conjunto de teste.
São medições da amostra de 100 MB, distintas da passagem de 1 GB acima.

| Encoding | Release | PGO | Protótipo de chaves curtas sem PGO |
|---|---:|---:|---:|
| gpt2 | 66,80 | 71,91 | 79,10 |
| cl100k_base | 64,15 | 68,78 | 81,15 |
| o200k_base | 59,89 | 62,74 | 71,90 |

O roteiro reproduz Release e PGO. A terceira coluna de vazão é de um experimento
local separado. O protótipo compara o comprimento e até oito bytes diretamente
na entrada da tabela hash. Para 3 bytes usa os três valores. Para 4 a 8 bytes
combina os primeiros e os últimos quatro bytes. Para comprimentos maiores
conserva a comparação completa. No CL100K, as instruções executadas caíram de
16,80 para 14,56 bilhões. O experimento também passou na comparação dos sete
encodings com os dois formatos de vocabulário. Esse experimento antecedeu a integração das chaves compactas descrita a seguir.

## Segunda rodada de otimizações

A referência desta rodada é a revisão `1b888cf`. Na amostra disjunta de
100.020.764 bytes, com Clang 23.1.2 em Release, uma thread fixa na CPU 3
e PGO desligado, foram comparadas as etapas cumulativas abaixo. Valores em
MB/s, mediana de três passagens. O scanner foi medido em uma segunda série,
com nova medição da versão imediatamente anterior como controle.

| Etapa | GPT-2 | CL100K | O200K |
|---|---:|---:|---:|
| Referência | 63,71 | 63,51 | 58,97 |
| Chaves de 3 a 8 bytes na própria tabela | 73,03 | 75,88 | 68,26 |
| Reuso do rank de cada merge curto | 77,20 | 78,90 | 71,77 |
| Controle antes de ampliar o scanner | 78,23 | 78,77 | 71,18 |
| Pontuação, espaços e quebras de linha ASCII | 110,37 | 105,52 | 99,63 |

O [teste do scanner](../tests/ascii.cpp) combina quatro elementos de um
alfabeto de 18 entradas, incluindo vazio, NUL, espaços, pontuação e Unicode.
Para cada prefixo que o scanner aceita, compara o limite em bytes diretamente
com o PCRE2 nas três famílias. O caminho curto do BPE evita consultar outra
vez o rank das partes já combinadas e para ao restarem duas partes, pois a
consulta do fragmento inteiro já falhou.

### LLVM e perf

O roteiro de profiling foi executado pelo NativeLab com a mesma divisão de
treino e teste. Cada variante verificou os 85.944.029 IDs por rodada.
Medianas de cinco rodadas, em MB/s. O PGO permanece opcional.

| Encoding | Release | PGO | Ciclos/byte em Release antes → depois |
|---|---:|---:|---:|
| gpt2 | 109,10 | 120,79 | 68,2 → 40,3 |
| cl100k_base | 102,68 | 116,12 | 69,5 → 42,4 |
| o200k_base | 97,67 | 109,02 | 80,6 → 44,9 |

No CL100K, o número de chamadas ao PCRE2 passou de 9,04 milhões para cerca
de 1,75 milhão. As falhas de cache caíram de 29,68 para 20,13 milhões, embora
sua proporção tenha subido porque houve menos referências. A busca da posição
na tabela hash passou a representar 36,8% das amostras de ciclos.

### Experimento separado com índice persistido

Um protótipo armazenou uma posição de 32 bits por rank no binário, usando
um hash determinístico para construir os mesmos endereços antes da carga.
Comparação de abertura no Clang 23, mediana de 15 processos por formato
com cache aquecido, alternando a ordem na CPU 3.

| Encoding | TKCXBIN1 | Com posições | Aumento do arquivo |
|---|---:|---:|---:|
| gpt2 | 4,82 ms | 4,43 ms | 25,6% |
| cl100k_base | 8,96 ms | 8,00 ms | 30,7% |
| o200k_base | 16,05 ms | 14,09 ms | 32,5% |

O ganho ficou abaixo de 2 ms por abertura. Mantivemos o formato TKCXBIN1
e a construção do índice em memória para preservar compatibilidade e evitar
o custo de distribuição adicional.

### Verificação final no enwik9 completo

Uma passagem por variante sobre 1.000.000.000 de bytes, com os três encodings
em paralelo, cada um em uma única thread nas CPUs 3, 7 e 10, respectivamente.
A referência anterior foi medida novamente na mesma sessão. Todas as variantes
conferiram os 856.324.017 IDs com tiktoken 0.14.0, inclusive o protótipo de
índice persistido e o formato TKCXBIN1. A tabela mostra a vazão em MB/s com os arquivos originais.

| Encoding | Clang 23 anterior | Clang 23 atual | GCC 14.2 atual | Clang 23 com PGO |
|---|---:|---:|---:|---:|
| gpt2 | 63,10 | 103,70 | 103,88 | 115,70 |
| cl100k_base | 60,88 | 100,64 | 101,08 | 109,24 |
| o200k_base | 55,75 | 95,16 | 98,39 | 101,70 |

Os 20 MB de treino do PGO fazem parte do arquivo completo. Use a comparação
de cinco rodadas na amostra disjunta para estimar o ganho de PGO em dados
fora do treino. A compilação padrão usa as três otimizações sem exigir PGO.

## Tabelas para chaves de três e quatro bytes

Na amostra de 100.020.764 bytes do enwik9, 20.171.676 das 33.470.631 buscas
na tabela hash do CL100K usaram três ou quatro bytes. Cada comprimento agora
tem uma tabela com entradas de oito bytes, quatro para a chave e quatro para
o rank. A chave reúne o primeiro e o último par de bytes. Em `abc` os pares
são `ab` e `bc`, iguais aos de `abbc`. As tabelas separadas distinguem esses
casos sem gravar o comprimento. O formato TKCXBIN1 permanece igual.

A carga conta os comprimentos pelos offsets e reserva até um terço de
ocupação nas tabelas curtas e até dois terços na geral. A capacidade de cada
tabela é uma potência de dois. A mistura do hash incorpora os bits altos da
chave antes da multiplicação. Clang e GCC expandem `lookup` e `position` nos
pontos de chamada. Por isso a porcentagem de amostras por função deixou de
ser diretamente comparável com a da versão anterior (`e08a540`).

### Memória e colisões

A memória abaixo soma as capacidades das tabelas hash em x86-64. Exclui o
texto do vocabulário, offsets e tabelas diretas de um e dois bytes. Uma
execução instrumentada contou cada posição examinada após a primeira,
incluindo buscas sem resultado. Os máximos são por consulta nessa amostra.

| Encoding | MiB antes → depois | Posições extras antes → depois | Máximo antes → depois |
|---|---:|---:|---:|
| gpt2 | 2 → 1,375 | 16.380.576 → 14.760.637 | 32 → 54 |
| cl100k_base | 4 → 3 | 13.044.021 → 11.655.838 | 34 → 43 |
| o200k_base | 8 → 5,5 | 15.178.915 → 14.308.812 | 81 → 59 |

No CL100K, as posições extras nas buscas de três e quatro bytes caíram de
4.655.094 para 1.572.415. Nas demais buscas subiram de 8.388.927 para
10.083.423 com a tabela geral menor. A redução no total foi de 10,6%.

### Vazão e perfil

Mediana em MB/s de cinco rodadas na CPU 3 do Ryzen 9 5900X, com Clang 23
em Release. A medição seguiu `benchmarks/profile.sh` no NativeLab, incluindo
também o executável anterior na alternância de ordem. Os 100 documentos de
teste são disjuntos dos 20 usados pelo LLVM para treinar o PGO.

| Encoding | Anterior | Atual | Ganho sem PGO | Atual com PGO |
|---|---:|---:|---:|---:|
| gpt2 | 109,78 | 119,39 | 8,8% | 125,62 |
| cl100k_base | 105,29 | 112,97 | 7,3% | 119,16 |
| o200k_base | 97,10 | 108,80 | 12,0% | 114,53 |

Contadores de `perf stat` sem PGO, em milhões, na região de tokenização.
A comparação usa a coleta da rodada anterior e uma nova coleta no mesmo host.

| Encoding | Ciclos antes → depois | Instruções antes → depois | Falhas de cache antes → depois |
|---|---:|---:|---:|
| gpt2 | 4.027 → 3.705 | 9.707 → 8.667 | 18,18 → 19,22 |
| cl100k_base | 4.240 → 4.022 | 10.233 → 9.204 | 20,13 → 23,24 |
| o200k_base | 4.493 → 4.195 | 10.588 → 9.567 | 25,77 → 29,74 |

As falhas de cache aumentaram nos três encodings, apesar da redução de
memória. No CL100K, `perf record` atribuiu 43,2% das amostras de ciclos a
`Index::small` e 22,5% a `append_piece`. Ambas incluem consultas expandidas
pelo compilador. Com `perf report --sort srcline`, as condições dos laços
de busca representam 11,26% das amostras nas tabelas curtas, 10,18% nas
chaves de cinco a oito bytes e 2,94% nas maiores. A soma dessas linhas
é 24,38%, próxima dos 23,81% das condições equivalentes na versão anterior.
Essas proporções não medem o tempo absoluto da busca.

### enwik9 completo após a divisão das tabelas

Uma passagem de 1.000.000.000 de bytes por variante, em MB/s, com as mesmas
CPUs 3, 7 e 10 da rodada anterior. Os executáveis anteriores foram medidos
novamente. As seis variantes, incluindo GCC 14.2 com TKCXBIN1, conferiram
todos os 856.324.017 IDs dos três encodings com tiktoken 0.14.0. O arquivo
completo inclui os 20 documentos de treino do PGO.

| Encoding | Clang 23 antes → depois | GCC 14.2 antes → depois | Clang 23 com PGO | GCC 14.2 com TKCXBIN1 |
|---|---:|---:|---:|---:|
| gpt2 | 106,05 → 115,55 | 108,28 → 110,00 | 121,54 | 109,40 |
| cl100k_base | 101,78 → 108,93 | 104,64 → 103,61 | 114,62 | 103,00 |
| o200k_base | 96,89 → 103,74 | 100,98 → 99,98 | 109,32 | 101,17 |

O GCC 14.2 variou entre −1,0% e +1,6% nessa passagem. Na amostra de 100 MB
em três rodadas na CPU 3, as medianas ficaram a menos de 1% da versão
anterior. Também testamos o efeito de `[[gnu::always_inline]]` no GCC com
a nova organização das tabelas, em MB/s.

| Encoding | Anterior | Atual | Sem forçar expansão | Forçando apenas lookup |
|---|---:|---:|---:|---:|
| gpt2 | 113,49 | 113,68 | 110,98 | 114,68 |
| cl100k_base | 108,29 | 109,08 | 105,37 | 111,27 |
| o200k_base | 105,99 | 106,62 | 103,11 | 107,03 |

Forçar apenas a expansão de `lookup` ganhou entre 0,4% e 2,0% sobre a
versão atual nessa amostra. Mantivemos a mesma configuração para os dois
compiladores até confirmar esse pequeno ganho em outros textos.

# tiktokencxx — compatibilidade com tiktoken e plano de otimização

**Decisão de implementação.** Primeiro, reproduzir os resultados do `tiktoken` com PCRE2 de 8 bits, os vocabulários originais e um BPE simples. Só iniciar as otimizações depois que a implementação C++ completa passar pelos testes de equivalência. Manter essa primeira implementação disponível para comparar cada mudança.

A [API C++](../include/tiktokencxx/tiktokencxx.hpp) já oferece os sete encodings. O [carregador](../src/vocabulary.cpp) valida os originais e os arquivos binários. O [pré-tokenizador](../src/encoding.cpp) usa PCRE2 com JIT opcional e um [scanner ASCII](../src/ascii.hpp). O [BPE](../src/bpe.cpp) usa tabelas de consulta e fila de prioridade. O [algoritmo inicial](../tests/reference.hpp) serve de referência nos testes. A [comparação com Python](../tests/compare.py) usa tiktoken 0.14.0. Os arquivos GPT-2 convertidos pela referência produziram os mesmos 50.256 ranks de `r50k_base`. No Harmony, os dois nomes do ID 200018 são aceitos e a decodificação usa `<|endofprompt|>`, como na referência testada. As seções abaixo registram o plano original. Os [resultados medidos](../benchmarks/README.md) identificam as mudanças já incorporadas.

## 1. Fixar a referência

Usar como referência principal a cópia de `.work/tiktoken` indicada para o projeto. Na elaboração deste plano, ela declara 0.14.0, revisão `79dc2c0`. O Python 3.11 local usa 0.8.0. Registrar a versão efetivamente executada em cada conjunto de testes. Regerar os resultados esperados com a referência escolhida antes de declarar equivalência.

| Fonte no repositório de referência | O que consultar |
|---|---|
| `tiktoken_ext/openai_public.py` | Expressões exatas, URLs, hashes SHA-256, IDs especiais e tamanho do vocabulário |
| `tiktoken/load.py` | Cache, leitura de Base64 e conversão dos arquivos de GPT-2 |
| `tiktoken/core.py` | Contratos públicos, políticas de especiais e decodificação |
| `src/lib.rs` | Segmentação, consulta direta e merges BPE |
| `tests/` | Casos de regressão do projeto original |

| Família de regras | Encodings | Dados ordinários |
|---|---|---|
| GPT-2 | `gpt2` | `vocab.bpe` e `encoder.json` convertidos |
| GPT-2 | `r50k_base` | `r50k_base.tiktoken` |
| GPT-2 | `p50k_base`, `p50k_edit` | `p50k_base.tiktoken` |
| CL100K | `cl100k_base` | `cl100k_base.tiktoken` |
| O200K | `o200k_base`, `o200k_harmony` | `o200k_base.tiktoken` |

Encodings que compartilham bytes e ranks podem ter conjuntos diferentes de tokens especiais. Verificar a disponibilidade de cada encoding na versão testada. O Python 0.8.0 local não oferece `o200k_harmony`.

## 2. Primeira implementação com PCRE2

### Vocabulários e instalação

- Aceitar arquivos locais e manter o uso offline. Prever download opcional no CMake para `data/encodings/`, com verificação SHA-256 pelos valores da referência. Instalar em `${CMAKE_INSTALL_DATADIR}/tiktokencxx/encodings/`.
- Para reutilizar o cache Python, consultar `TIKTOKEN_CACHE_DIR`, depois `DATA_GYM_CACHE_DIR` e por fim `data-gym-cache` no diretório temporário. Uma variável vazia desativa o cache. O nome em cache é o SHA-1 da URL. Verificar o conteúdo pelo SHA-256 esperado.
- Cada linha não vazia de um arquivo `.tiktoken` contém bytes em Base64 e um rank decimal. Preservar NUL e sequências UTF-8 parciais. Validar formato, limites de `uint32_t`, unicidade, cobertura dos 256 bytes nos vocabulários oficiais e colisões com especiais. Tratar lacunas de IDs explicitamente.
- Manter padrões e especiais no registro de encodings. Esses dados não vêm nas linhas Base64. Planejar `get_encoding(nome)` e, depois, `encoding_for_model(modelo)`.

### Integração C++20

Usar `libpcre2-8` via `pkg-config` e `PCRE2_CODE_UNIT_WIDTH=8` dentro da implementação. O módulo gerado `pcre2_8b` do `cxx_execute` é uma alternativa local já experimentada. Evitar caminhos pessoais e tipos PCRE2 no cabeçalho público e em `import tiktokencxx;`.

Manter os alvos `tiktokencxx::tiktokencxx` e `tiktokencxx::tiktokencxx_module`. Para a biblioteca estática, recriar a dependência de link no pacote CMake instalado e declarar `Requires.private: libpcre2-8` no arquivo `.pc`. Testar consumidores externos com cabeçalho, módulo e `pkg-config --static` após mover o prefixo de instalação.

### Caminho do texto aos IDs

1. Receber texto UTF-8 com comprimento explícito. Separar o contrato de texto do contrato de bytes arbitrários. Não normalizar, remover acentos ou alterar capitalização.
2. Em `encode_ordinary`, tratar tudo como texto. Em `encode`, aplicar `allowed_special` e `disallowed_special`. Por padrão, rejeitar especiais conhecidos. Localizar os permitidos com uma expressão separada de literais escapados e emitir seus IDs diretamente. Tratar os demais como texto quando a política permitir.
3. Compilar o `pat_str` original uma vez por encoding com `PCRE2_UTF | PCRE2_UCP`. Gerenciar recursos por RAII e separar os dados mutáveis de cada execução concorrente. Começar pelo interpretador. Avaliar JIT depois da equivalência.
4. Para cada intervalo ordinário, iterar pelas correspondências em ordem. Exigir cobertura contínua, avanço positivo e consumo até o fim. Usar os offsets em bytes para entregar `std::string_view` a `encode_single_piece`. Propagar erros de UTF-8 e do motor sem perder texto silenciosamente.
5. Se o fragmento inteiro existir no vocabulário, emitir seu ID. Caso contrário, começar pelos bytes individuais, unir o par adjacente de menor rank disponível e desempatar pela posição mais à esquerda. Reconsiderar os vizinhos e repetir até não haver merge. Nunca cruzar limites de fragmentos ou especiais.
6. Em `decode_bytes`, concatenar os bytes exatos de cada ID. Em `decode`, aplicar a política de UTF-8 sobre o resultado completo. Um caractere pode ocupar vários tokens. Testar IDs inválidos, especiais e substituição de sequências inválidas.

### Ordem das alternativas a preservar

Na posição atual vence a primeira alternativa que casa. Recomeçar na posição seguinte ao fragmento consumido. A tabela resume os padrões para orientar testes e futuros scanners. A fonte normativa continua sendo o `pat_str` da versão fixada.

| Ordem | GPT-2 / R50K / P50K | CL100K | O200K |
|---|---|---|---|
| 1 | Contração minúscula | Contração sem distinguir caixa | Prefixo opcional, classe alta zero ou mais vezes, classe baixa uma ou mais vezes, contração opcional |
| 2 | Espaço ASCII opcional e letras | Prefixo opcional e letras | Prefixo opcional, classe alta uma ou mais vezes, classe baixa zero ou mais vezes, contração opcional |
| 3 | Espaço ASCII opcional e números | 1 a 3 números | 1 a 3 números |
| 4 | Espaço ASCII opcional e símbolos | Igual ao GPT-2, seguido de zero ou mais CR/LF | Igual ao GPT-2, seguido de zero ou mais CR/LF ou barras `/` |
| 5 | Espaços até o fim do texto | Espaços até o fim do texto | Espaços até a última quebra CR/LF da sequência |
| 6 | Espaços com lookahead negativo | Espaços até a última quebra CR/LF da sequência | Espaços com lookahead negativo |
| 7 | Um espaço em branco | Espaços com lookahead negativo | Sequência de espaços em branco |
| 8 | — | Um espaço em branco | — |

- Contrações reconhecidas incluem `'s`, `'t`, `'re`, `'ve`, `'m`, `'ll` e `'d`. O200K pode anexá-las à palavra.
- Prefixo é um caractere fora de CR, LF, letras e números. Símbolos excluem espaços em branco, letras e números. Distinguir o espaço ASCII literal da classe Unicode `\s` e números `\p{N}` de dígitos decimais.
- No O200K, a classe alta reúne `Lu, Lt, Lm, Lo, M` e a baixa reúne `Ll, Lm, Lo, M`. A interseção importa para marcas combinantes e escritas sem distinção de caixa.
- A regra `\s+(?!\S)` pode deixar o último espaço para a próxima correspondência quando há texto adiante. Testar espaços finais, tabulações, CRLF e sequências mistas.

Exemplo de fragmentos para `I'm camelCase 12345!\n`, com a quebra de linha representada por escape.

```text
GPT-2   ["I", "'m", " camelCase", " 12345", "!", "\n"]
CL100K  ["I", "'m", " camelCase", " ", "123", "45", "!\n"]
O200K   ["I'm", " camel", "Case", " ", "123", "45", "!\n"]
```

## 3. Critérios para liberar as otimizações

**Exigir zero divergências conhecidas no escopo declarado.** A igualdade de contagem e o teste de ida e volta sozinhos não demonstram igualdade dos IDs.

- [ ] Gerar casos reproduzíveis com o Python de referência. Registrar versão, revisão, encoding, hash do vocabulário, padrão, política de especiais, semente e bytes de entrada em Base64. Guardar IDs esperados, bytes decodificados e erros esperados.
- [ ] Comparar a sequência completa e ordenada de IDs de `encode_ordinary`, `encode` e fragmentos individuais. Comparar `decode_bytes`, texto decodificado e rejeições. Executar o BPE C++ no teste integral.
- [ ] Instrumentar os limites de fragmentos em bytes para localizar divergências. A biblioteca Python `regex` ajuda no diagnóstico. Confirmar diferenças com o núcleo Rust da versão fixada. Investigar qualquer diferença de segmentação mesmo quando os IDs coincidirem.
- [ ] Cobrir vazio, NUL, todos os bytes no BPE, português, código, JSON, números longos, contrações, caixa mista, espaços finais, CRLF, emoji com ZWJ, CJK, árabe, marcas combinantes, Unicode recente, especiais adjacentes e entradas longas ou repetitivas.
- [ ] Rodar testes oficiais aplicáveis, casos aleatórios reproduzíveis e testes CTest do pacote instalado. Reduzir cada falha ao menor exemplo possível e mantê-lo como regressão.
- [ ] Registrar primeiro índice divergente, bytes ao redor, IDs e versões Unicode dos motores. Resolver diferenças antes de trocar a implementação padrão. Repetir a matriz para cada otimização, inclusive com caminhos alternativos forçados.

**Evidência preliminar.** O protótipo local em `build/pcre-probe/` usou PCRE2 10.42, Unicode 14.0.0 e JIT. Em 1.007 entradas por família, os cortes coincidiram com Python `regex`. Para CL100K e O200K, os IDs coincidiram usando o BPE do próprio Python. Dois casos adicionais, `a\U00011F04b` e `a\U0001E030b`, mostraram diferenças de corte sem diferença nos IDs verificados. Preservar esses casos. O protótipo fica em diretório de build descartável e não comprova equivalência da biblioteca C++.

## 4. Depois da equivalência — vocabulário pré-processado

Prioridade proposta para os primeiros experimentos. Medir separadamente o custo de abrir o vocabulário, consultar ranks e executar merges antes de escolher o formato definitivo.

### Formato implementado

O [conversor](../tools/pack.py) é acionado pelo CMake com
`TIKTOKENCXX_PRECOMPUTE_VOCABULARIES=ON`. O formato `TKCXBIN1` contém
a assinatura de oito bytes, a quantidade de posições de rank em 32 bits,
o SHA-256 do original em 32 bytes e os offsets de 32 bits por rank com
um offset final. Offsets repetidos indicam lacunas. Seguem 256 ranks de
um byte, 65.536 ranks de pares e os bytes dos tokens concatenados.
Os inteiros são little-endian e a tabela de pares usa 0xffffffff para ausência
nos vocabulários oficiais. O leitor verifica o SHA-256 de todo o arquivo
contra uma constante específica do encoding antes de interpretar os offsets.
Ele copia os bytes em memória e constrói o índice hash para tokens maiores.
Mapeamento de arquivo e flags adicionais continuam em avaliação.

### Conversão offline e distribuição

Criar a ferramenta independente `tiktoken-pack` para validar os arquivos originais, decodificar Base64, converter ranks com `std::from_chars`, classificar tokens e construir índices uma única vez.

```sh
# Interface proposta
tiktoken-pack --encoding cl100k_base --input cl100k_base.tiktoken \
    --output cl100k_base.tiktokenbin
```

Prever `TIKTOKENCXX_BUILD_TOOLS` e `TIKTOKENCXX_PRECOMPUTE_VOCABULARIES` no CMake. Instalar os binários junto aos dados originais quando solicitados. Manter o leitor original como referência e alternativa. A API poderá oferecer `Encoding::map(caminho)` além de `get_encoding(nome)`.

### Layout candidato de .tiktokenbin

| Seção | Conteúdo e uso |
|---|---|
| Cabeçalho | Assinatura, versão, ordem dos bytes, tamanho total, encoding, contagens, comprimento máximo e offsets e tamanhos das seções |
| Metadados | Hash dos dados de origem, versão Unicode, padrão, versão das flags e algoritmo de hash |
| Um byte | 256 ranks de 32 bits, 1 KiB |
| Dois bytes | 65.536 ranks de 32 bits, 256 KiB |
| Descritores | Offset relativo à área de bytes, comprimento e flags de cada token |
| Bytes | Conteúdo bruto concatenado, sem terminador obrigatório |
| Índice de pesquisa | Tabela hash pré-calculada para sequências maiores |
| Especiais | Mapeamento explícito de nomes e IDs, inclusive esparsos |

Usar offsets relativos, larguras fixas e representação explícita em disco. Não gravar ponteiros, objetos STL ou depender do preenchimento de structs pelo compilador. Validar versão, alinhamento, limites, overflow de somas e produtos, IDs, sentinelas e consistência dos índices antes de expor qualquer view. Rejeitar arquivos truncados, incompatíveis ou adulterados. Testar conversão determinística e equivalência de todas as entradas com o leitor original.

Mapear o arquivo somente para leitura. O proprietário do mapeamento deve sobreviver a todos os `std::span` e `std::string_view` derivados. Permitir leitura em buffer onde `mmap` não estiver disponível. Um vocabulário imutável pode ser compartilhado entre threads.

### Descritores e flags

Um descritor de 8 bytes pode usar offset de 32 bits, tamanho de 16 bits e flags de 16 bits. Validar os limites durante a conversão. Para 200 mil entradas, são cerca de 1,53 MiB de descritores. Indexar diretamente pelo rank somente em intervalos densos. Guardar flags adicionais em uma seção separada se isso melhorar o acesso aos dados mais usados.

| Grupo | Propriedades candidatas |
|---|---|
| Representação | ASCII, UTF-8 válido, começa com byte de continuação, termina com sequência incompleta |
| Conteúdo | Somente letras, números, espaços ou símbolos, presença de maiúsculas, minúsculas e quebras de linha |
| Limites | Começa ou termina com espaço ASCII, um byte, dois bytes |
| Identidade | Token especial |
| Merges | É prefixo ou sufixo próprio de um token maior, pode estender à direita ou à esquerda |

Calcular propriedades lexicais Unicode apenas quando fizerem sentido para os bytes. Um token parcial pode ser perfeitamente válido no BPE. As flags só ficam disponíveis depois de identificar o token. A pré-tokenização ainda precisa classificar o texto recebido.

### Consultas e merges

- **Um e dois bytes.** Consultar `single_byte[b]` e `double_byte[(uint32_t(a) << 8) | b]` com bytes sem sinal. Reservar uma sentinela para ausência se ela não conflitar com ranks válidos. A primeira rodada do BPE pode consultar todos os pares adjacentes assim.
- **Sequências maiores.** Avaliar endereçamento aberto com hash estável, fingerprint de 32 bits e rank de 32 bits. Confirmar tamanho e conteúdo em caso de coincidência. Limitar sondagens. Comparar com hashing perfeito, preservando a verificação de chaves ausentes.
- **Extensões possíveis.** Marcar um token como extensível à direita se for prefixo próprio de algum token maior, e à esquerda se for sufixo próprio. Pular a consulta de um par somente quando uma das extensões necessárias for impossível. As flags são condições necessárias, não garantem o merge.
- **Fragmentos longos.** O núcleo atual reexamina pares e remove elementos do vetor a cada merge. Comparar a varredura simples para fragmentos curtos com uma fila de prioridade para os longos, como em `tiktoken/src/lib.rs`. Ordenar por rank e posição original, manter vizinhos, invalidar candidatos obsoletos e recomputar apenas pares afetados. Medir o ponto de troca.
- **Alocações.** Emitir diretamente no vetor final, reutilizar buffers por chamada ou thread e trabalhar com intervalos de bytes. Evitar construir strings para consultar o vocabulário.

## 5. Depois da equivalência — pré-tokenização

### PCRE2 e scanners escalares

1. Medir o JIT do PCRE2 isoladamente, incluindo o custo de compilação e o retorno ao interpretador quando indisponível.
2. Implementar um cursor UTF-8 com posição em bytes, leitura antecipada, consumo de sequências, limite opcional e restauração da posição quando uma regra falhar. Emitir fragmentos por callback, preservando o texto original.
3. Compartilhar classificação e operações comuns. Especializar as três famílias na ordem da seção 2. Testar cada scanner contra PCRE2 e Python. Preservar PCRE2 como referência e para padrões personalizados suportados.
4. Gerar tabelas Unicode versionadas com `tools/generate_unicode.py`. Usar tabela ASCII de 128 posições e máscaras para letras, caixa, marcas, números, espaços, CR e LF. Comparar com ICU ou utf8proc se a manutenção dos dados justificar uma dependência. Verificar a versão das propriedades e as regras de caixa da referência.
5. Se o número de famílias crescer, avaliar uma DSL como a do `llama.cpp`, com conjuntos, concatenação, alternativas ordenadas, repetição, literais, caixa e lookahead. O projeto usa construção de Thompson e permite um scanner especializado por padrão. Para três famílias, medir primeiro o custo de manter scanners diretos.

Referências locais no `llama.cpp` da revisão `9835ebd03` incluem `src/llama-vocab.cpp`, `src/llama-vocab-regex.{h,cpp}`, `src/unicode.cpp`, `src/unicode-data.cpp` e `scripts/gen-unicode-data.py`. O scanner Llama 3 inspira o CL100K, mas a regra de espaços finais precisa seguir o padrão do tiktoken.

### SIMD para ASCII e leitura de arquivos

Adaptar as ideias de `dotenv/include/dotenv_simd.hpp`, `dotenv/src/dotenv_simd.cpp` e do leitor mapeado. A contagem de delimitadores usa AVX2 explícito. O visitante de linhas usa `string_view::find`, uma boa referência para medir se vale a pena vetorizar.

- Escolher a implementação uma vez em runtime. Manter caminho escalar portátil, isolar AVX2 em funções ou unidades próprias e avaliar NEON em ARM. Não exigir AVX2 do binário inteiro.
- Ler blocos completos de 32 bytes com `_mm256_loadu_si256`. Obter a máscara de bytes não ASCII com `_mm256_movemask_epi8`. Usar `std::countr_zero` para localizar o primeiro e continuar com o decodificador UTF-8.
- Gerar máscaras para maiúsculas, minúsculas, dígitos, espaços, CR/LF, apóstrofos e símbolos. Combinar máscaras e usar `std::countr_one` para consumir sequências, respeitando a prioridade das regras.
- Preservar o estado entre blocos, inclusive em `programação`, contrações, CRLF, grupos numéricos e transições de caixa. Não dividir uma palavra ao mudar de caminho. Tratar a cauda sem ler além do buffer. Testar comprimentos 31/32/33 e 63/64/65 e todos os alinhamentos.
- Na conversão dos vocabulários, procurar espaço e LF em paralelo, contar delimitadores com `std::popcount` e processar linhas como views. Avaliar Base64 vetorizado se a conversão for relevante no perfil.

## 6. Como decidir o que incorporar

Manter uma referência reproduzível de PCRE2 e vocabulário original. Mudar uma variável por experimento e repetir os testes da seção 3 antes de aceitar qualquer ganho.

| Medição | Comparações |
|---|---|
| Inicialização fria e quente | Texto, binário lido, binário mapeado, compilação PCRE2 com e sem JIT |
| Pré-tokenização | PCRE2, scanner escalar, AVX2 e NEON sobre o mesmo corpus |
| BPE | Consulta direta, tabelas de pares, hash, flags de extensão e fila de prioridade |
| Uso completo | Latência mediana e p95, bytes/s, tokens/s, alocações, memória residente e tamanho dos arquivos |

Separar entradas curtas e longas, ASCII, português, textos multilíngues, código, espaços repetidos e símbolos. Registrar CPU, compilador, opções de Release, número de threads, versões e corpus. Medir também a primeira consulta após o mapeamento. Manter uma otimização somente se preservar os resultados e apresentar benefício mensurável no uso pretendido.

# tiktokencxx

Biblioteca C++20 para tokenização BPE com os padrões do tiktoken 0.14.0,
PCRE2 de 8 bits e vocabulários originais. A biblioteca funciona offline.
Carregue o encoding uma vez e reutilize a instância.

```cpp
#include <tiktokencxx/tiktokencxx.hpp>

int main() {
    const auto enc = tiktokencxx::get_encoding("cl100k_base", "build/data/encodings");
    const auto ids = enc.encode("hello world"); // 15339, 1917
    const auto special = enc.encode("<|endoftext|>", {.allow_all = true}); // 100257
    return enc.decode(ids) == "hello world" && special.size() == 1 ? 0 : 1;
}
```

| Encoding | Arquivo original |
|---|---|
| `gpt2`, `r50k_base` | `r50k_base.tiktoken` |
| `p50k_base`, `p50k_edit` | `p50k_base.tiktoken` |
| `cl100k_base` | `cl100k_base.tiktoken` |
| `o200k_base`, `o200k_harmony` | `o200k_base.tiktoken` |

O segundo argumento de `get_encoding` aceita um arquivo ou diretório, inclusive
um cache do Python com nomes derivados das URLs. Sem argumento, a busca usa
`TIKTOKEN_CACHE_DIR`, depois `DATA_GYM_CACHE_DIR` e, na ausência das duas,
`data-gym-cache` no diretório temporário. Uma variável vazia desativa o cache.
Se não encontrar a entrada, procura em `share/tiktokencxx/encodings` no prefixo
configurado. Se mudar o prefixo durante a instalação, informe o diretório
explicitamente. O carregador verifica o SHA-256 antes de ler os ranks.

- `encode` exige UTF-8 válido e rejeita especiais conhecidos por padrão.
  Use `{.allowed = {"<|endoftext|>"}}` para autorizar marcadores específicos.
  Um conjunto explícito em `SpecialTokens::disallowed` substitui a rejeição
  padrão e tem precedência sobre as permissões.
- `encode_ordinary` trata todos os marcadores como texto comum.
- `decode_bytes` preserva os bytes. `decode` substitui sequências inválidas
  por U+FFFD ou lança `std::invalid_argument` com `DecodeErrors::strict`.
  IDs desconhecidos lançam `std::out_of_range`.
- `Encoding(Ranks)` continua disponível para vocabulários próprios com
  `encode_single_piece`, `decode_bytes` e `decode`. O chamador fornece a segmentação.

## Compilação e comparação

Instale CMake 3.28+, pkg-config, PCRE2 com Unicode e OpenSSL com os cabeçalhos
de desenvolvimento. O download é opcional. Para usar arquivos locais, substitua
`-DTIKTOKENCXX_DOWNLOAD_VOCABS=ON` por `-DTIKTOKENCXX_VOCAB_DIR=/caminho/absoluto`.
Por padrão o CMake usa `data/encodings` dentro do diretório de compilação.
Os arquivos originais disponíveis na configuração são instalados com a biblioteca.

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DTIKTOKENCXX_DOWNLOAD_VOCABS=ON
cmake --build build
printf 'Olá, mundo!' | build/tiktokencxx cl100k_base build/data/encodings
ctest --test-dir build --output-on-failure
cmake --install build --prefix "$PWD/build/prefix"
```

Com os quatro arquivos locais e Python com `tiktoken==0.14.0`, habilite
`-DTIKTOKENCXX_TEST_PYTHON=ON` para comparar cada rank, os IDs gerados e a
decodificação. O teste inclui o conversor GPT-2 do Python quando as entradas
de cache de `vocab.bpe` e `encoder.json` também estão no diretório.
GoogleTest habilita testes unitários adicionais. O módulo C++20 é opcional
com `-DTIKTOKENCXX_BUILD_MODULE=ON` e requer compilador e gerador compatíveis.

## Desempenho

A biblioteca consulta diretamente tokens de um e dois bytes. Nos vocabulários
oficiais, duas tabelas hash separam as chaves de três e quatro bytes. Cada
entrada guarda a chave completa e o rank em oito bytes. A tabela geral compara
chaves de até oito bytes como um inteiro de 64 bits mais o comprimento.
Ela também atende às chaves de três e quatro bytes dos vocabulários
personalizados, que podem usar qualquer rank de 32 bits. Para chaves maiores
que oito bytes, a biblioteca compara todos os bytes.
O BPE reaproveita o rank dos merges em fragmentos de até 64 bytes e usa
uma fila de prioridade nos maiores. O scanner ASCII cobre palavras, números,
pontuação e espaços com limites inequívocos. O PCRE2 processa o primeiro
fragmento, valida o UTF-8 e resolve os casos ambíguos e Unicode.
Desative essas duas otimizações de segmentação com
`-DTIKTOKENCXX_ASCII=OFF -DTIKTOKENCXX_PCRE2_JIT=OFF`.
Diferenças de versão Unicode ainda podem afetar a segmentação.

Para converter os originais disponíveis em arquivos `.tiktokenbin` durante
a compilação, habilite `-DTIKTOKENCXX_PRECOMPUTE_VOCABULARIES=ON`. O conversor
usa Python 3 e a biblioteca padrão. O exemplo usa GCC 14 e arquivos locais.

```sh
cmake -S . -B build/gcc14 -G Ninja -DCMAKE_CXX_COMPILER=g++-14 \
  -DCMAKE_BUILD_TYPE=Release -DTIKTOKENCXX_BUILD_MODULE=ON \
  -DTIKTOKENCXX_VOCAB_DIR="$PWD/build/vocab" \
  -DTIKTOKENCXX_PRECOMPUTE_VOCABULARIES=ON
cmake --build build/gcc14
printf 'Olá, mundo!' | build/gcc14/tiktokencxx cl100k_base build/gcc14/packed
```

Em um diretório explícito ou no diretório de instalação, um arquivo binário
existente tem prioridade. Para forçar o original, informe o caminho completo
do arquivo `.tiktoken`. Ambos os formatos são verificados por SHA-256 e
funcionam sem Python em tempo de execução.

Consulte o [benchmark enwik9](benchmarks/README.md) e o
[plano de validação e otimização](docs/plano-tokenizacao.md).

## Consumer

Pass the install prefix in `CMAKE_PREFIX_PATH` when configuring the consumer.

```cmake
find_package(tiktokencxx 0.1 CONFIG REQUIRED)
target_link_libraries(app PRIVATE tiktokencxx::tiktokencxx)
```

For `import tiktokencxx;`, use the following in a CMake 3.28+ consumer.

```cmake
find_package(tiktokencxx 0.1 CONFIG REQUIRED COMPONENTS module)
target_link_libraries(app PRIVATE tiktokencxx::tiktokencxx_module)
```

Both targets are also available with `add_subdirectory` when their respective
features are enabled. The module source is installed even in a header-only
consumer workflow. Use `pkg-config --static --cflags --libs tiktokencxx` for the static
library and `pkg-config --variable=cxx_module_tiktokencxx tiktokencxx` to
locate the module source.

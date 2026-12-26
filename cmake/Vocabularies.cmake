option(TIKTOKENCXX_DOWNLOAD_VOCABS "Fetch and install the official vocabularies" OFF)
set(TIKTOKENCXX_VOCAB_DIR "${PROJECT_BINARY_DIR}/data/encodings" CACHE PATH
    "Directory containing the original .tiktoken files")

# tiktoken 0.14.0, tiktoken_ext/openai_public.py
set(vocab_entries "")
option(TIKTOKENCXX_PRECOMPUTE_VOCABULARIES "Pack available .tiktoken files at build time" OFF)
if(TIKTOKENCXX_PRECOMPUTE_VOCABULARIES)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(packed_dir "${PROJECT_BINARY_DIR}/packed")
    add_custom_target(tiktokencxx_vocabularies ALL)
endif()

function(register_vocab name digest packed_digest)
    set(url "https://openaipublic.blob.core.windows.net/encodings/${name}.tiktoken")
    string(SHA1 cache_key "${url}")
    set(vocab_entries "${vocab_entries}    {\"${name}\", \"${cache_key}\", \"${digest}\", \"${packed_digest}\"},\n" PARENT_SCOPE)
    set(path "${TIKTOKENCXX_VOCAB_DIR}/${name}.tiktoken")
    if(TIKTOKENCXX_DOWNLOAD_VOCABS)
        file(DOWNLOAD "${url}" "${path}" EXPECTED_HASH "SHA256=${digest}" TLS_VERIFY ON)
    endif()
    if(EXISTS "${path}")
        file(SHA256 "${path}" actual)
        if(NOT actual STREQUAL digest)
            message(FATAL_ERROR "Unexpected SHA-256 for ${path}")
        endif()
        if(TIKTOKENCXX_PRECOMPUTE_VOCABULARIES)
            set(packed "${packed_dir}/${name}.tiktokenbin")
            add_custom_command(OUTPUT "${packed}"
                COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tools/pack.py"
                    "${path}" "${packed}" "${digest}"
                DEPENDS "${path}" "${PROJECT_SOURCE_DIR}/tools/pack.py"
                VERBATIM)
            add_custom_target(tiktokencxx_pack_${name} DEPENDS "${packed}")
            add_dependencies(tiktokencxx_vocabularies tiktokencxx_pack_${name})
            if(TIKTOKENCXX_INSTALL)
                install(FILES "${packed}" DESTINATION "${CMAKE_INSTALL_DATADIR}/tiktokencxx/encodings")
            endif()
        endif()
        if(TIKTOKENCXX_INSTALL)
            install(FILES "${path}" DESTINATION "${CMAKE_INSTALL_DATADIR}/tiktokencxx/encodings")
        endif()
    endif()
endfunction()

register_vocab(r50k_base 306cd27f03c1a714eca7108e03d66b7dc042abe8c258b44c199a7ed9838dd930
    bb062145505198fa7dd72325d626e24d858b65a59817a2a07ad16c4a984b58ce)
register_vocab(p50k_base 94b5ca7dff4d00767bc256fdd1b27e5b17361d7b8a5f968547f9f23eb70d2069
    65308fa233bed7cbdd7dc28dddf315b1dcd673994e62ba633438af748b4bb01f)
register_vocab(cl100k_base 223921b76ee99bde995b7ff738513eef100fb51d18c93597a113bcffe865b2a7
    08afb7dd30c4618f37bac3fdc015c73ece754948b1f8caf62cca9b8cd28b77f4)
register_vocab(o200k_base 446a9538cb6c348e3516120d7c08b09f57c36495e2acfffe59a5bf8b0cfb1a2d
    5a4ddb89e07080514bea57c8692a36ce2bcff94e0ebfbf58b16a7fbef54a4a33)
configure_file(cmake/vocab.inc.in generated/vocab.inc @ONLY)

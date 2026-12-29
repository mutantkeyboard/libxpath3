# The replay driver runs the seed corpus as regression tests with any
# compiler. The real fuzz target needs libFuzzer, which comes with
# compiler-rt: clang on Linux has it, Apple's clang ships without the
# fuzzer runtime (ld: library 'libclang_rt.fuzzer_osx.a' not found).
# The usual way to fuzz is therefore Docker (.gitlab-ci/run-local.sh
# fuzz) and CI; on a Mac, the workaround below fuzzes natively.
#
# Homebrew LLVM's compiler-rt is complete:
# brew install llvm, then configure this option with
# CC=$(brew --prefix llvm)/bin/clang. If linking fails with Apple's ld,
# add -fuse-ld=lld, and a "duplicate libraries: -lc++" warning is a
# known harmless one (https://github.com/llvm/llvm-project/issues/102630).
# See https://llvm.org/docs/LibFuzzer.html and the same situation in
# Bitcoin Core's fuzzing guide,
# https://github.com/bitcoin/bitcoin/blob/master/doc/fuzzing.md#macos-hints-for-libfuzzer
fuzz_seed = files(
    'seed/arith20',
    'seed/calls31',
    'seed/calls_inject',
    'seed/err_lex',
    'seed/err_syntax',
    'seed/flwor31',
    'seed/fold31',
    'seed/fold_inject',
    'seed/fold_oom',
    'seed/hof31',
    'seed/inject',
    'seed/kinds20',
    'seed/noctx',
    'seed/paren_chain',
    'seed/path31',
    'seed/quant30',
    'seed/static31',
    'seed/static_err',
    'seed/static_inject',
    'seed/types31',
)

fuzz_replay = executable(
    'xp3parse',
    'xp3parse.c',
    '../test/testalloc.c',
    xpath3_src,
    xp3version_h,
    include_directories: inc,
    dependencies: [libxml2_dep, m_dep],
    c_args: ['-DXP3_STATIC', '-DXP3_FUZZ_DRIVER'],
)
test('fuzz-replay', fuzz_replay, args: fuzz_seed)

# The evaluation fuzzer compares optimized and unoptimized evaluation
fuzz_eval_seed = files(
    'seed-eval/arrays',
    'seed-eval/arrays_apply_find',
    'seed-eval/arrays_atomize',
    'seed-eval/arrays_errors',
    'seed-eval/arrays_functions',
    'seed-eval/arrays_inject',
    'seed-eval/arrays_level30',
    'seed-eval/arrays_shared',
    'seed-eval/big_range',
    'seed-eval/constants',
    'seed-eval/context_attr',
    'seed-eval/context_text',
    'seed-eval/dates_aggregate',
    'seed-eval/dates_arith',
    'seed-eval/dates_arith_errors',
    'seed-eval/dates_arith_inject',
    'seed-eval/dates_cast',
    'seed-eval/dates_clock',
    'seed-eval/dates_compare',
    'seed-eval/dates_functions',
    'seed-eval/dates_functions_inject',
    'seed-eval/dates_functions_level20',
    'seed-eval/dates_ietf',
    'seed-eval/dates_inject',
    'seed-eval/dates_level20',
    'seed-eval/dates_sequences',
    'seed-eval/doc',
    'seed-eval/doc_errors',
    'seed-eval/doc_inject',
    'seed-eval/doc_level20',
    'seed-eval/doc_other',
    'seed-eval/flwor',
    'seed-eval/format',
    'seed-eval/format_errors',
    'seed-eval/format_inject',
    'seed-eval/format_level20',
    'seed-eval/format_number',
    'seed-eval/format_number_errors',
    'seed-eval/format_number_inject',
    'seed-eval/format_number_level30',
    'seed-eval/function_items',
    'seed-eval/function_items_chain',
    'seed-eval/function_items_cross',
    'seed-eval/function_items_depth',
    'seed-eval/function_items_errors',
    'seed-eval/function_items_inject',
    'seed-eval/function_items_level30',
    'seed-eval/functions',
    'seed-eval/functions_inject',
    'seed-eval/generate_id',
    'seed-eval/higher_order',
    'seed-eval/higher_order_errors',
    'seed-eval/higher_order_inject',
    'seed-eval/higher_order_level30',
    'seed-eval/higher_order_sort',
    'seed-eval/inject',
    'seed-eval/inject_late',
    'seed-eval/json',
    'seed-eval/json_errors',
    'seed-eval/json_inject',
    'seed-eval/json_level30',
    'seed-eval/json_options',
    'seed-eval/level20',
    'seed-eval/maps',
    'seed-eval/maps_errors',
    'seed-eval/maps_functions',
    'seed-eval/maps_inject',
    'seed-eval/maps_keys',
    'seed-eval/maps_level30',
    'seed-eval/maps_merge',
    'seed-eval/misc',
    'seed-eval/misc_errors',
    'seed-eval/misc_inject',
    'seed-eval/mixed_depth',
    'seed-eval/paths',
    'seed-eval/pruning',
    'seed-eval/qname',
    'seed-eval/qname_errors',
    'seed-eval/qname_inject',
    'seed-eval/qname_level20',
    'seed-eval/regex',
    'seed-eval/regex_backref',
    'seed-eval/regex_errors',
    'seed-eval/regex_flags',
    'seed-eval/regex_inject',
    'seed-eval/siblings',
    'seed-eval/simple_map',
    'seed-eval/skipped_error',
    'seed-eval/unicode',
)

fuzz_eval_replay = executable(
    'xp3eval',
    'xp3eval.c',
    '../test/testalloc.c',
    xpath3_src,
    xp3version_h,
    include_directories: inc,
    dependencies: [libxml2_dep, m_dep],
    c_args: ['-DXP3_STATIC', '-DXP3_FUZZ_DRIVER'],
)
test('fuzz-eval-replay', fuzz_eval_replay, args: fuzz_eval_seed)

# The regular expression fuzzer compares the Pike VM with the
# backtracking matcher
fuzz_regex_seed = files(
    'seed-regex/anchors',
    'seed-regex/backrefs',
    'seed-regex/backtrack',
    'seed-regex/basic',
    'seed-regex/classes',
    'seed-regex/errors',
    'seed-regex/extended',
    'seed-regex/fold',
    'seed-regex/inject',
    'seed-regex/inject_backtrack',
    'seed-regex/level20',
    'seed-regex/lines',
    'seed-regex/literal',
    'seed-regex/nesting',
    'seed-regex/pathological',
    'seed-regex/quantifiers',
    'seed-regex/size',
    'seed-regex/utf8',
)

fuzz_regex_replay = executable(
    'xp3regex',
    'xp3regex.c',
    '../test/testalloc.c',
    xpath3_src,
    xp3version_h,
    include_directories: inc,
    dependencies: [libxml2_dep, m_dep],
    c_args: ['-DXP3_STATIC', '-DXP3_FUZZ_DRIVER'],
)
test('fuzz-regex-replay', fuzz_regex_replay, args: fuzz_regex_seed)

# The JSON fuzzer parses with fn:parse-json and fn:json-doc and checks
# that liberal and duplicates keep their invariants
fuzz_json_seed = files(
    'seed-json/deep',
    'seed-json/deep_objects',
    'seed-json/doc_backslash_liberal',
    'seed-json/doc_backslash_nonxml',
    'seed-json/doc_control',
    'seed-json/doc_malformed',
    'seed-json/doc_utf16be',
    'seed-json/doc_utf16le',
    'seed-json/doc_utf32be_bom',
    'seed-json/doc_utf32le',
    'seed-json/doc_utf8_bom',
    'seed-json/duplicates_last',
    'seed-json/duplicates_reject',
    'seed-json/duplicates_twice',
    'seed-json/escape',
    'seed-json/fallback',
    'seed-json/fallback_escape',
    'seed-json/inject',
    'seed-json/inject_doc',
    'seed-json/inject_fallback',
    'seed-json/liberal',
    'seed-json/numbers',
    'seed-json/strings',
    'seed-json/syntax',
    'seed-json/values',
)

fuzz_json_replay = executable(
    'xp3json',
    'xp3json.c',
    '../test/testalloc.c',
    xpath3_src,
    xp3version_h,
    include_directories: inc,
    dependencies: [libxml2_dep, m_dep],
    c_args: ['-DXP3_STATIC', '-DXP3_FUZZ_DRIVER'],
)
test('fuzz-json-replay', fuzz_json_replay, args: fuzz_json_seed)

if get_option('fuzzer')
    executable(
        'xp3eval-fuzz',
        'xp3eval.c',
        '../test/testalloc.c',
        xpath3_src,
        xp3version_h,
        include_directories: inc,
        dependencies: [libxml2_dep, m_dep],
        c_args: ['-DXP3_STATIC', '-fsanitize=fuzzer'],
        link_args: ['-fsanitize=fuzzer'],
    )
    executable(
        'xp3regex-fuzz',
        'xp3regex.c',
        '../test/testalloc.c',
        xpath3_src,
        xp3version_h,
        include_directories: inc,
        dependencies: [libxml2_dep, m_dep],
        c_args: ['-DXP3_STATIC', '-fsanitize=fuzzer'],
        link_args: ['-fsanitize=fuzzer'],
    )
    executable(
        'xp3json-fuzz',
        'xp3json.c',
        '../test/testalloc.c',
        xpath3_src,
        xp3version_h,
        include_directories: inc,
        dependencies: [libxml2_dep, m_dep],
        c_args: ['-DXP3_STATIC', '-fsanitize=fuzzer'],
        link_args: ['-fsanitize=fuzzer'],
    )
    executable(
        'xp3parse-fuzz',
        'xp3parse.c',
        '../test/testalloc.c',
        xpath3_src,
        xp3version_h,
        include_directories: inc,
        dependencies: [libxml2_dep, m_dep],
        c_args: ['-DXP3_STATIC', '-fsanitize=fuzzer'],
        link_args: ['-fsanitize=fuzzer'],
    )
endif

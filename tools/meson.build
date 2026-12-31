# The xpath3 command-line tool (xp3cli.c), built against the library as
# an application would build it, with its manual page. Each case of
# test/ runs as a test of its own (test/runtool.c).

xpath3_tool = executable(
    'xpath3',
    'xp3cli.c',
    dependencies: xpath3_dep,
    install: true,
)
install_man(files('../doc/xpath3.1'))

runtool = executable(
    'runtool',
    'test/runtool.c',
)

tool_cases = [
    'allow-doc',
    'allow-env',
    'allow-env-not-utf8',
    'arrays',
    'atomic',
    'atomic-types',
    'created-trees',
    'default-namespace',
    'doc-refused',
    'document',
    'document-text',
    'document-types',
    'empty-result',
    'env-refused',
    'error-malformed-file',
    'error-max-steps',
    'error-missing-file',
    'error-missing-value',
    'error-namespace-syntax',
    'error-no-context',
    'error-pointer',
    'error-pointer-end',
    'error-pointer-eval',
    'error-pointer-lines',
    'error-pointer-tab',
    'error-pointer-utf8',
    'error-syntax',
    'error-text-types',
    'error-type',
    'error-undeclared-prefix',
    'error-unknown-option',
    'false-result',
    'help',
    'json-doc',
    'json-doc-refused',
    'level-20',
    'maps',
    'mixed-sequence',
    'namespace',
    'node-kinds',
    'node-kinds-text',
    'node-kinds-types',
    'no-file',
    'one-file',
    'positional',
    'positional-dash',
    'positional-file',
    'stdin',
    'trace',
    'two-files',
    'unparsed-text',
    'unparsed-text-refused',
    'var',
    'version',
]

tool_data = meson.current_source_dir() / 'test' / 'data'

# runtool runs the tool in the data directory, so every path it gets is
# absolute: the tool's too, which Meson would give relative to the build
# directory
foreach name : tool_cases
    test(
        name,
        runtool,
        args: [
            xpath3_tool.full_path(),
            meson.current_source_dir() / 'test' / name + '.case',
            tool_data,
            meson.current_build_dir(),
        ],
        depends: xpath3_tool,
        suite: 'tools',
    )
endforeach

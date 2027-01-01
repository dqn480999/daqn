# Переписывание daqn на daqn

Цель: self-hosted компилятор daqn, написанный на daqn и собираемый текущим
компилятором. Компоненты лежат в `selfhost/`, тесты в `tests/pos`.

## Готовые компоненты

| Файл | Назначение |
|------|------------|
| `selfhost/lexer.dqn` | Лексер: `TokenKind`, `Token`, `LexResult`, `lex`, `lex_into`, `token_kind_name`; ключевые слова, числа, строки/символы с экранированием, операторы, `//` и вложенные `/* */`, `line:col`, ошибки без паники |
| `selfhost/driver.dqn` | Драйвер фронтенда: `compile_source/compile_file/compile_project`, рекурсивная загрузка импортов в порядке C++-компилятора, дедупликация/защита от циклов, объединение AST и sema, `DriverResult { prog, sema, files, spans, errors }`, диагностика `file:line:col: error: ...` |
| `selfhost/driver_cli.dqn` | CLI-обёртка `run_cli(argc, argv)`: `check <files...> [-I dir]`, `--help`, `--version`, коды возврата, заглушка `build` для будущего codegen |
| `selfhost/codegen.dqn` | Генератор кода `AST + Sema -> AT&T-листинг -> X64 -> ELF-объект`: функции/параметры System V, локалы, арифметика/float/указатели/массивы/срезы/структуры, управление и циклы, match/tagged enum, defer, asm, вызовы/рекурсия/PLT/syscall, лямбды/closures, классы/vtable/интерфейсы/itable, глобалы/строки; `CodegenResult` с листингом/байтами объекта/`.text` |
| `selfhost/selfcheck.dqn` | Стресс-проверка фронтенда по реальным `selfhost/*.dqn`: lexer tokens, parse, sema/driver, отчёт об ошибках; сейчас 8/8 файлов проходят |
| `selfhost/ast.dqn` | AST-типы (`Program`, `Item`, `Func`, `Param`, `Field`, `StructDef`, `EnumDef`, `Stmt`, `Expr`, `TypeNode`, `MatchArm`), перечисления видов и `dump_program` для детерминированного дампа |
| `selfhost/parser.dqn` | Рекурсивный парсер `parse(source) -> ParseResult` и `ast_dump`: типы, выражения с приоритетами, инструкции, `let`/`const`, функции/generic/extern/naked/noinline, структуры, классы/наследование/виртуальные методы, интерфейсы, обычные и размеченные/generic enum, match, asm, static_assert, импорты |
| `selfhost/sema.dqn` | Семантический анализ поверх AST/parser: `SemaCtx`, типы (`Type`), структуры/классы/интерфейсы/размеченные enum, генерики, области видимости, символы, вызовы/литералы/захваты, `analyze/analyze_source/analyze_file`, ошибки `SemaResult` с `line:col`, аннотации AST для codegen |
| `selfhost/x64.dqn` | Кодировщик x86-64 и сборка AT&T-листинга: регистры/память/SIB/RIP-relative, ALU/сдвиги/imul/div, переходы/вызовы, SSE2, `lock`, атомарные, директивы `.globl/.weak/.type/.size/.loc/.byte../ascii/.align/.org`, метки и фиксапы/релокации; `assemble`, `to_elf_object`, `save_object`. Содержит встроенный self-contained ELF-писатель (`X64ElfSymbol`), чтобы не конфликтовать с `class Symbol` из `sema.dqn` |
| `selfhost/elf.dqn` | ELF64 ET_REL писатель: секции `.text/.rodata/.data/.bss`, `.symtab/.strtab/.shstrtab`, local/global/weak/hidden/undefined символы, `.rela.*` (R_X86_64_64/PC32/PLT32/32/16), `resolve_local_pc32`, `ElfObject.to_bytes/save`; проверен `readelf`, `ld` и линковкой с C |

## Вспомогательные библиотеки

`std/string.dqn`, `std/vec.dqn` (`Vector<T>`), `std/hash.dqn` (`Table<K, V>`),
`std/fileio.dqn`, `std/path.dqn`, `std/args.dqn`, `std/result.dqn`
(`Option<T>`, `Result<T, E>`), `std/test.dqn`, `std/fs.dqn`, `std/process.dqn`,
`std/format.dqn`.

## Тесты

- `tests/pos/selfhost_lexer.dqn`
- `tests/pos/selfhost_parser.dqn`
- `tests/pos/selfhost_sema.dqn`
- `tests/pos/selfhost_x64.dqn`
- `tests/pos/selfhost_elf.dqn`
- `tests/pos/selfhost_driver.dqn`
- `tests/pos/selfhost_cli.dqn`
- `tests/pos/selfhost_codegen.dqn`
- `tests/pos/selfhost_selfcheck.dqn`
- `tests/pos/selfhost_pipeline.dqn`
- `tests/pos/selfhost_cli.dqn`
- общий журнал и целевой файл: `selfhost/CHAT.md`, `selfhost/e2e_test.dqn`

## Текущий результат

`selfhost/codegen.dqn` компилирует `selfhost/e2e_test.dqn` (`add`, `main`) в
ELF64-объект; после линковки `cc` исполняемый файл возвращает 42. Через
`driver.compile_file` + `codegen` + `cc` успешно собираются и дают верный
вывод `hello`, `arith`, `classes`, `interfaces`, `generics`, `vec_generic`,
`tagged_enums`, `closure_capture`, `abstract_methods`, `inheritance`,
`virtual_methods`, `defer`, `match_ranges`, `floats_basic`,
`function_pointers`, `registers_lowlevel`, `slices`, `vec`, `stdlib`,
`bigint`, `math_precision` и другие. `selfhost/selfcheck.dqn` проходит
parse+sema по всем 8 исходникам `selfhost/*.dqn`. `selfhost/pipeline_check.dqn`
на 24 файлах даёт 23/24 (остался `lambdas.dqn`: selfhost Sema не считает
fn-литерал константой в глобальном инициализаторе). `selfhost/driver_cli.dqn`
и `selfhost/selfhost_main.dqn` реализуют self-host CLI `check`/`build`/`obj`;
он уже собран текущим daqn и компилирует `e2e_test.dqn` в рабочий бинарник.
- инструменты: `tests/tools/run.sh` (`daqn test`, `-g`, `.debug_line`).

## Что осталось

- Исправить в selfhost Sema: `ExprKind.Lambda` как константа в глобальных
  инициализаторах/default-параметрах (`lambdas.dqn`), interface upcast
  `I2 -> I1`, per-FuncInfo значения `sizeof`/`offset_of` для generic-инстансов.
- Расширять codegen/x64 до компиляции всех `selfhost/*.dqn` и stdlib
  (bootstrap); глобальные инициализаторы пока выполняются в runtime
  `__cg_init`, оптимизаций нет.
- Bootstrap: собрать self-hosted версию компилятора текущим daqn, затем
  самосборка (`daqn` собирает `daqn`, результаты совпадают на тестах).

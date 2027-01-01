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
`bigint`, `math_precision`, `lambdas`, `mixed_features` и другие.
`selfhost/selfcheck.dqn` проходит parse+sema по всем 8 исходникам
`selfhost/*.dqn`. `selfhost/pipeline_check.dqn` на 24 файлах даёт **24/24**:
selfhost Sema считает fn-литералы константами в глобальных инициализаторах
и default-параметрах, поддерживает interface upcast `I2 -> I1` и
per-FuncInfo значения `sizeof`/`offset_of` для generic-инстансов (C++
`src/sema.cpp` также поддерживает interface upcast). `selfhost/driver_cli.dqn`
и `selfhost/selfhost_main.dqn` реализуют self-host CLI
`check`/`build`/`obj`/`run`/`listing` (аргументы после `--`, shell-quoting,
временные файлы удаляются).

**Bootstrap fixed point достигнут.** Через self-hosted пайплайн собираются все
10 корней `selfhost/*.dqn` (`lexer`, `ast`, `parser`, `elf`, `x64`, `sema`,
`codegen`, `driver`, `driver_cli`, `selfhost_main`) в ELF64-объекты. Stage1
`selfhost_main`, слинкованный через `cc -lm` (`/tmp/daqn_boot1`), умеет
`--version`/`check`/`build`/`obj` и собирает `e2e_test` с кодом возврата 42.
Stage1 компилирует `selfhost/selfhost_main.dqn` в объект и командой `build`
собирает stage2; stage2 компилирует себя в объект, байт-в-байт совпадающий с
объектом stage1: размер 1894984 байта, sha256
`3f8c61854db424db5085e5f1b89777bbf32863ff15c7eba20998deacef57fcf2`.
Для `mixed_features.dqn` добавлена self-tail-call оптимизация, устранившая
переполнение стека на глубокой рекурсии.
- инструменты: `tests/tools/run.sh` (`daqn test`, `-g`, `.debug_line`).

## Что осталось

- Довести self-hosted компилятор до функционального паритета с C++ `daqn`
  (CLI-флаги `--freestanding`, `--protect`, `daqn test`, `-g`, `obj`/линковка,
  диагностика, оптимизации), заменить установленный `daqn` self-hosted версией.
- Расширение codegen/x64 (статически инициализированные глобалы вместо
  `__cg_init`, constant folding/оптимизации, `asm16/asm32`, полный набор
  директив/инструкций, DWARF `.debug_line` в self-hosted ELF).
- Расширить регрессионный набор self-hosted компилятора: `pipeline_check`
  24/24, `selfhost_codegen` по 10 корням и bootstrap-тест
  `tests/tools/bootstrap.sh` (включён в `tests/tools/run.sh`): stage1,
  собранный текущим daqn, компилирует `selfhost_main.dqn` в объект и умеет
  собрать им `build`-командой исполняемый stage2, который компилирует себя с
  байт-идентичным объектом
  (1894984 байта, sha256 `3f8c61854db424db5085e5f1b89777bbf32863ff15c7eba20998deacef57fcf2`).

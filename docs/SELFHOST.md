# Переписывание daqn на daqn

Цель: self-hosted компилятор daqn, написанный на daqn и собираемый текущим
компилятором. Компоненты лежат в `selfhost/`, тесты в `tests/pos`.

## Готовые компоненты

| Файл | Назначение |
|------|------------|
| `selfhost/lexer.dqn` | Лексер: `TokenKind`, `Token`, `LexResult`, `lex`, `lex_into`, `token_kind_name`; ключевые слова, числа, строки/символы с экранированием, операторы, `//` и вложенные `/* */`, `line:col`, ошибки без паники |
| `selfhost/ast.dqn` | AST-типы (`Program`, `Item`, `Func`, `Param`, `Field`, `StructDef`, `EnumDef`, `Stmt`, `Expr`, `TypeNode`, `MatchArm`), перечисления видов и `dump_program` для детерминированного дампа |
| `selfhost/parser.dqn` | Рекурсивный парсер `parse(source) -> ParseResult` и `ast_dump`: типы, выражения с приоритетами, инструкции, `let`/`const`, функции/generic/extern/naked/noinline, структуры, классы/наследование/виртуальные методы, интерфейсы, обычные и размеченные/generic enum, match, asm, static_assert, импорты |
| `selfhost/sema.dqn` | Семантический анализ поверх AST/parser: `SemaCtx`, типы (`Type`), структуры/классы/интерфейсы/размеченные enum, генерики, области видимости, символы, вызовы/литералы/захваты, `analyze/analyze_source/analyze_file`, ошибки `SemaResult` с `line:col`, аннотации AST для codegen |
| `selfhost/x64.dqn` | Кодировщик x86-64 и сборка AT&T-листинга: регистры/память/SIB/RIP-relative, ALU/сдвиги/imul/div, переходы/вызовы, SSE2, `lock`, атомарные, директивы `.globl/.weak/.type/.size/.loc/.byte../ascii/.align/.org`, метки и фиксапы/релокации; `assemble`, `to_elf_object`, `save_object` |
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
- общий журнал и целевой файл: `selfhost/CHAT.md`, `selfhost/e2e_test.dqn`
- инструменты: `tests/tools/run.sh` (`daqn test`, `-g`, `.debug_line`).

## Что осталось

- Генератор кода AST + Sema -> x86-64 листинг (`selfhost/codegen.dqn`).
- Драйвер: импорты/чтение файлов, парсинг -> sema -> codegen -> ELF-объект,
  вызов `cc`/линковка, CLI-флаги.
- Bootstrap: сначала компиляция self-hosted версии текущим daqn, затем
  самосборка (`daqn` собирает `daqn`, результаты совпадают на тестах).

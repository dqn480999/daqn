# Стандартная библиотека daqn

Модули находятся в каталоге `std/` и подключаются директивой
`import "std/имя.dqn";`. Все модули написаны на daqn и используют libc или
системные вызовы Linux. Некоторые функции требуют `import "std/io.dqn";` только
для печати в примерах.

## std/io.dqn

Ввод-вывод через stdio и POSIX `write`/`read`.

Внешние функции:

```daqn
extern fn write(fd: i32, buf: *u8, count: u64) -> i64;
extern fn read(fd: i32, buf: *u8, count: u64) -> i64;
extern fn printf(fmt: *u8, ...) -> i32;
extern fn puts(s: *u8) -> i32;
extern fn putchar(c: i32) -> i32;
extern fn strlen(s: *u8) -> u64;
extern fn exit(code: i32) -> void;
extern fn open(path: *u8, flags: i32, mode: i32) -> i32;
extern fn close(fd: i32) -> i32;
```

Функции:

```daqn
fn print(s: *u8) -> void;
fn println(s: *u8) -> void;
fn print_i64(x: i64) -> void;
fn println_i64(x: i64) -> void;
fn print_u64(x: u64) -> void;
fn println_u64(x: u64) -> void;
fn print_f64(x: f64) -> void;
fn println_f64(x: f64) -> void;
fn print_f32(x: f32) -> void;
fn println_f32(x: f32) -> void;
fn print_bool(b: bool) -> void;
fn eprint(s: *u8) -> void;
fn eprintln(s: *u8) -> void;
fn panic(msg: *u8) -> void;
fn write_slice(fd: i32, s: []u8) -> i64;
fn print_slice(s: []u8) -> void;
fn println_slice(s: []u8) -> void;
fn eprint_slice(s: []u8) -> void;
fn eprintln_slice(s: []u8) -> void;
```

`print_f64`, `println_f64`, `print_f32` и `println_f32` используют формат
`printf("%g", ...)`. `panic` печатает сообщение в stderr и завершает процесс с
кодом 1.

## std/mem.dqn

Обёртки над функциями стандартной библиотеки C.

```daqn
fn malloc(size: u64) -> *u8;
fn calloc(count: u64, size: u64) -> *u8;
fn realloc(p: *u8, size: u64) -> *u8;
fn free(p: *u8) -> void;
fn memcpy(dst: *u8, src: *u8, n: u64) -> *u8;
fn memmove(dst: *u8, src: *u8, n: u64) -> *u8;
fn memset(dst: *u8, value: i32, n: u64) -> *u8;
fn memcmp(a: *u8, b: *u8, n: u64) -> i32;
fn alloc_zeroed(count: u64, size: u64) -> *u8;
fn alloc_bytes(count: u64, size: u64) -> *u8;
```

`alloc_zeroed` вызывает `calloc(count, size)`. `alloc_bytes` вызывает
`malloc(count * size)`. Обе функции возвращают `null` при нехватке памяти.

## std/str.dqn

Строки C (`*u8`, завершённые нулём) и срезы байтов.

```daqn
fn str_length(s: *u8) -> u64;
fn str_eq(a: *u8, b: *u8) -> bool;
fn str_cmp(a: *u8, b: *u8) -> i64;
fn str_copy(dst: *u8, src: *u8) -> u64;
fn str_starts_with(s: *u8, prefix: *u8) -> bool;
fn str_find(s: *u8, needle: *u8) -> i64;
fn parse_i64(s: *u8) -> i64;
fn parse_u64(s: *u8) -> u64;
fn str_slice(s: *u8, lo: u64, hi: u64) -> []u8;
fn slice_copy_cstr(s: []u8, dst: *u8, cap: u64) -> u64;
fn slice_eq(a: []u8, b: []u8) -> bool;
fn str_contains(haystack: *u8, needle: *u8) -> bool;
fn str_count(haystack: *u8, needle: *u8) -> i64;
fn str_clone(s: *u8) -> *u8;
fn str_to_upper(s: *u8) -> void;
fn str_to_lower(s: *u8) -> void;
fn str_trim(s: *u8) -> []u8;
```

- `str_find` возвращает индекс первого вхождения или -1.
- `parse_i64` и `parse_u64` разбирают десятичное число без проверки ошибок;
  при отсутствии цифр возвращают 0.
- `str_clone` выделяет память через `malloc`; освобождать нужно через `free`.
- `str_to_upper` и `str_to_lower` изменяют строку на месте.
- `str_trim` возвращает срез без ведущих и завершающих пробельных символов.
- `slice_copy_cstr` копирует байты среза и добавляет завершающий ноль,
  возвращает число записанных байт без нуля.

## std/vec.dqn

Класс `Vec`: динамический массив элементов `i64`.

```daqn
class Vec {
    fn new() -> Vec;
    fn with_capacity(cap: i64) -> Vec;
    fn reserve(self, need: i64) -> void;
    fn push(self, value: i64) -> void;
    fn pop(self) -> i64;
    fn get(self, index: i64) const -> i64;
    fn set(self, index: i64, value: i64) -> void;
    fn size(self) const -> i64;
    fn capacity(self) const -> i64;
    fn clear(self) -> void;
    fn reverse(self) -> void;
    fn slice(self, lo: i64, hi: i64) const -> []i64;
    fn free(self) -> void;
}
```

Границы в `get`, `set`, `pop` не проверяются. После `free` объект нельзя
использовать без повторной инициализации.

### Обобщённый `Vector<T>`

```daqn
class Vector<T> {
    fn new() -> Vector<T>;
    fn with_capacity(cap: i64) -> Vector<T>;
    fn reserve(self, need: i64) -> void;
    fn push(self, value: T) -> void;
    fn pop(self) -> T;
    fn get(self, index: i64) -> T;
    fn set(self, index: i64, value: T) -> void;
    fn size(self) const -> i64;
    fn capacity(self) const -> i64;
    fn clear(self) -> void;
    fn reverse(self) -> void;
    fn insert(self, index: i64, value: T) -> void;
    fn remove(self, index: i64) -> T;
    fn data_ptr(self) -> *T;
    fn slice(self, lo: i64, hi: i64) -> []T;
    fn free(self) -> void;
}
```

`Vector<T>` хранит элементы через `sizeof(T)` и `memcpy`/`memmove`, поэтому
работает с `i64`, указателями, структурами и классами. Границы индексов не
проверяются. `pop` на пустом векторе возвращает нулевое значение `T`.

## std/bytes.dqn

Класс `ByteBuf`: расширяемый буфер байтов.

```daqn
class ByteBuf {
    fn new() -> ByteBuf;
    fn with_capacity(cap: i64) -> ByteBuf;
    fn reserve(self, extra: i64) -> void;
    fn push(self, b: u8) -> void;
    fn append(self, src: *u8, count: i64) -> void;
    fn append_slice(self, s: []u8) -> void;
    fn append_u8(self, v: u8) -> void;
    fn append_u16_le(self, v: u16) -> void;
    fn append_u32_le(self, v: u32) -> void;
    fn append_u64_le(self, v: u64) -> void;
    fn at(self, i: i64) const -> u8;
    fn set(self, i: i64, b: u8) -> void;
    fn read_u16_le(self, off: i64) const -> u16;
    fn read_u32_le(self, off: i64) const -> u32;
    fn read_u64_le(self, off: i64) const -> u64;
    fn slice(self, lo: i64, hi: i64) const -> []u8;
    fn len(self) const -> i64;
    fn capacity(self) const -> i64;
    fn data_ptr(self) const -> *u8;
    fn clear(self) -> void;
    fn free(self) -> void;
}
```

Многобайтовые значения записываются и читаются в порядке little-endian.
Границы и смещения не проверяются.

## std/strbuf.dqn

Класс `StrBuf`: расширяемая строка с завершающим нулём.

```daqn
class StrBuf {
    fn new() -> StrBuf;
    fn with_capacity(capacity: u64) -> StrBuf;
    fn reserve(self, extra: u64) -> void;
    fn push(self, c: u8) -> void;
    fn append_n(self, s: *u8, n: u64) -> void;
    fn append(self, s: *u8) -> void;
    fn append_i64(self, value: i64) -> void;
    fn append_u64(self, value: u64) -> void;
    fn append_hex(self, value: u64, upper: bool) -> void;
    fn len(self) const -> u64;
    fn capacity(self) const -> u64;
    fn cstr(self) const -> *u8;
    fn clear(self) -> void;
    fn free(self) -> void;
}
```

`len` не включает завершающий ноль. `cstr` возвращает указатель на буфер,
пригодный для передачи в функции C.

## std/arena.dqn

Класс `Arena`: bump-аллокатор с линейным выделением памяти.

```daqn
class Arena {
    fn new(capacity: u64) -> Arena;
    fn alloc(self, size: u64, align: u64) -> *u8;
    fn alloc_zero(self, size: u64, align: u64) -> *u8;
    fn reset(self) -> void;
    fn used(self) const -> u64;
    fn capacity(self) const -> u64;
    fn remaining(self) const -> u64;
    fn free(self) -> void;
}
```

`alloc` возвращает `null`, если в арене недостаточно места. `reset` сохраняет
выделенный буфер и сбрасывает указатель текущей позиции в начало.

## std/format.dqn

Форматирование чисел в буфер без stdio.

```daqn
fn fmt_u64(value: u64, buf: *u8, cap: u64) -> u64;
fn fmt_i64(value: i64, buf: *u8, cap: u64) -> u64;
fn fmt_hex(value: u64, buf: *u8, cap: u64, upper: bool) -> u64;
fn append_str(dst: *u8, pos: u64, cap: u64, src: *u8) -> u64;
fn append_i64(dst: *u8, pos: u64, cap: u64, value: i64) -> u64;
fn append_hex(dst: *u8, pos: u64, cap: u64, value: u64, upper: bool) -> u64;
```

Функции `fmt_*` записывают число в `buf` без завершающего нуля и возвращают
число записанных байт. Функции `append_*` записывают данные в позицию `pos`,
не выходят за `cap` и возвращают новую позицию. Для шестнадцатеричного вывода
префикс `0x` не добавляется.

## std/sort.dqn

Сортировка и поиск для массивов `i64`.

```daqn
fn swap_i64(a: *i64, b: *i64) -> void;
fn insertion_sort_range(a: *i64, lo: i64, hi: i64) -> void;
fn partition_i64(a: *i64, lo: i64, hi: i64) -> i64;
fn quicksort_i64(a: *i64, lo: i64, hi: i64) -> void;
fn sort_i64(a: *i64, n: i64) -> void;
fn bsearch_i64(a: *i64, n: i64, key: i64) -> i64;
fn is_sorted_i64(a: *i64, n: i64) -> bool;
```

`sort_i64` сортирует по возрастанию, используя быструю сортировку с медианой
из трёх и вставками на малых отрезках. `bsearch_i64` возвращает индекс
найденного элемента или -1.

## std/generic.dqn

Обобщённые функции для типов, поддерживающих сравнение, присваивание и
арифметику.

```daqn
fn min<T>(a: T, b: T) -> T;
fn max<T>(a: T, b: T) -> T;
fn clamp<T>(x: T, lo: T, hi: T) -> T;
fn swap<T>(a: *T, b: *T) -> void;
fn set<T>(p: *T, value: T) -> void;
fn deref<T>(p: *T) -> T;
fn reverse<T>(s: []T) -> void;
fn index_of<T>(s: []T, value: T) -> i64;
fn contains<T>(s: []T, value: T) -> bool;
fn count_of<T>(s: []T, value: T) -> i64;
fn fill<T>(s: []T, value: T) -> void;
fn count_if<T>(s: []T, pred: fn(T) -> bool) -> i64;
fn find_if<T>(s: []T, pred: fn(T) -> bool) -> i64;
fn map<T, U>(input: []T, output: []U, f: fn(T) -> U) -> i64;
fn sort<T>(s: []T) -> void;
fn sum<T>(s: []T) -> T;
```

`index_of` и `find_if` возвращают -1 при отсутствии результата. `map`
возвращает число обработанных элементов. `sort` использует сортировку
вставками. `sum` инициализирует аккумулятор нулём, приведённым к `T`.

Дополнительные обобщённые функции для срезов `[]T`:

```daqn
fn filter<T>(input: []T, output: []T, pred: fn(T) -> bool) -> i64;
fn fold<T, U>(input: []T, init: U, f: fn(U, T) -> U) -> U;
fn each<T>(input: []T, f: fn(T) -> void) -> void;
fn any<T>(input: []T, pred: fn(T) -> bool) -> bool;
fn all<T>(input: []T, pred: fn(T) -> bool) -> bool;
```

`filter` возвращает число записанных элементов; `fold` накапливает значение
произвольного типа `U`; `any`/`all` используют короткое замыкание.

## std/func.dqn

Функции высшего порядка для `[]i64`.

```daqn
fn map_i64(input: []i64, output: []i64, f: fn(i64) -> i64) -> i64;
fn each_i64(input: []i64, f: fn(i64) -> void) -> void;
fn fold_i64(input: []i64, init: i64, f: fn(i64, i64) -> i64) -> i64;
fn filter_i64(input: []i64, output: []i64, pred: fn(i64) -> bool) -> i64;
fn any_i64(input: []i64, pred: fn(i64) -> bool) -> bool;
fn all_i64(input: []i64, pred: fn(i64) -> bool) -> bool;
fn find_i64(input: []i64, pred: fn(i64) -> bool) -> i64;
```

`map_i64` и `filter_i64` возвращают число записанных элементов. `find_i64`
возвращает индекс или -1. `any_i64` и `all_i64` используют короткое замыкание.

## std/hash.dqn

Класс `HashMap`: хеш-таблица с открытой адресацией и tombstones.

```daqn
fn hash_i64(key: i64) -> u64;

class HashMap {
    fn new() -> HashMap;
    fn with_capacity(capacity: u64) -> HashMap;
    fn put(self, key: i64, value: i64) -> bool;
    fn has(self, key: i64) const -> bool;
    fn get(self, key: i64, out: *i64) -> bool;
    fn get_or(self, key: i64, fallback: i64) const -> i64;
    fn remove(self, key: i64) -> bool;
    fn size(self) const -> u64;
    fn capacity(self) const -> u64;
    fn clear(self) -> void;
    fn free(self) -> void;
}
```

`put` возвращает `true`, если вставлен новый ключ, и `false`, если значение
существующего ключа обновлено. `get` записывает значение в `out` и возвращает
`true` при наличии ключа. `remove` возвращает `true`, если ключ был удалён.
Таблица автоматически растёт при заполнении.

### Обобщённая таблица `Table<K, V>`

```daqn
class Table<K, V> {
    fn new(hash_fn: fn(K) -> u64, eq_fn: fn(K, K) -> bool) -> Table<K, V>;
    fn with_capacity(cap: u64, hash_fn: fn(K) -> u64, eq_fn: fn(K, K) -> bool) -> Table<K, V>;
    fn put(self, key: K, value: V) -> bool;
    fn has(self, key: K) -> bool;
    fn get(self, key: K, out: *V) -> bool;
    fn get_or(self, key: K, fallback: V) -> V;
    fn remove(self, key: K) -> bool;
    fn size(self) const -> u64;
    fn capacity(self) const -> u64;
    fn clear(self) -> void;
    fn free(self) -> void;
}
```

Открытая адресация с tombstones и ростом при заполнении 3/4. Ключи и
значения копируются через `sizeof(K)`/`sizeof(V)` и `memcpy`, поэтому
поддерживаются агрегатные ключи и значения. `put` возвращает `true` для нового
ключа и `false` при обновлении существующего. Требуются корректные `hash_fn` и
`eq_fn`.

## std/rand.dqn

Класс `Rng`: генератор псевдослучайных чисел xorshift64*.

```daqn
class Rng {
    fn new(seed: u64) -> Rng;
    fn next_u64(self) -> u64;
    fn next_range(self, lo: i64, hi: i64) -> i64;
    fn next_bool(self) -> bool;
    fn shuffle_i64(self, a: *i64, n: i64) -> void;
}
```

`next_range` возвращает значение в полуоткрытом интервале `[lo, hi)`.
Нулевое начальное состояние заменяется ненулевой константой.

## std/fs.dqn

Класс `File`: обёртка над файловым дескриптором POSIX.

```daqn
class File {
    fn open_read(path: *u8) -> File;
    fn open_write(path: *u8) -> File;
    fn open_append(path: *u8) -> File;
    fn open_rw(path: *u8) -> File;
    fn from_fd(fd: i32) -> File;
    fn ok(self) const -> bool;
    fn descriptor(self) const -> i32;
    fn read(self, buf: *u8, count: u64) -> i64;
    fn write(self, buf: *u8, count: u64) -> i64;
    fn write_str(self, s: *u8) -> i64;
    fn seek(self, offset: i64, whence: i32) -> i64;
    fn rewind(self) -> i64;
    fn size(self) -> i64;
    fn close(self) -> void;
}
```

При ошибке открытия поле дескриптора содержит отрицательное значение,
`ok()` возвращает `false`. `write_str` записывает строку C без завершающего
нуля. `size` определяет размер файла через `lseek(fd, 0, SEEK_END)` и
перемещает позицию в начало файла.

## std/atomic.dqn

Атомарные операции и барьеры памяти. Реализованы через `naked fn` и
инструкции с префиксом `lock`.

```daqn
naked fn atomic_load(p: *i64) -> i64;
naked fn atomic_store(p: *i64, value: i64) -> void;
naked fn atomic_xchg(p: *i64, value: i64) -> i64;
naked fn atomic_add(p: *i64, value: i64) -> i64;
naked fn atomic_sub(p: *i64, value: i64) -> i64;
naked fn atomic_cas(p: *i64, expected: i64, desired: i64) -> i64;
naked fn atomic_or(p: *i64, mask: i64) -> i64;
naked fn atomic_and(p: *i64, mask: i64) -> i64;
naked fn atomic_xor(p: *i64, mask: i64) -> i64;
fn fence_seq_cst() -> void;
fn fence_acquire() -> void;
fn fence_release() -> void;
fn cpu_pause() -> void;
```

`atomic_add`, `atomic_sub`, `atomic_xchg`, `atomic_or`, `atomic_and`,
`atomic_xor` возвращают предыдущее значение. `atomic_cas` возвращает
предыдущее значение; при равенстве `expected` записывает `desired`.
Барьеры используют `mfence`, `lfence`, `sfence`, `cpu_pause` использует
`pause`.

## std/bits.dqn

Операции над 64-битными словами.

```daqn
fn popcount64(x: u64) -> u64;
fn clz64(x: u64) -> u64;
fn ctz64(x: u64) -> u64;
fn rotl64(x: u64, n: u64) -> u64;
fn rotr64(x: u64, n: u64) -> u64;
fn bswap64(x: u64) -> u64;
fn bswap32(x: u32) -> u32;
fn is_pow2_u64(x: u64) -> bool;
fn next_pow2_u64(x: u64) -> u64;
```

Для нулевого аргумента `clz64` и `ctz64` возвращают 64. `next_pow2_u64(0)`
возвращает 1, для значений, уже являющихся степенью двойки, возвращает само
значение.

## std/time.dqn

Время и задержки через `clock_gettime` и `nanosleep`.

```daqn
const CLOCK_REALTIME: i32 = 0;
const CLOCK_MONOTONIC: i32 = 1;

type Timespec = struct {
    sec: i64,
    nsec: i64,
};

fn now_monotonic_ns() -> i64;
fn now_unix_ns() -> i64;
fn now_unix_sec() -> i64;
fn sleep_ns(ns: i64) -> void;
fn sleep_us(us: i64) -> void;
fn sleep_ms(ms: i64) -> void;
```

`now_monotonic_ns` подходит для измерения интервалов, `now_unix_ns` для
системного времени.

## std/process.dqn

Окружение и управление процессом через libc.

```daqn
fn env_get(name: *u8) -> *u8;
fn env_or(name: *u8, fallback: *u8) -> *u8;
fn env_set(name: *u8, value: *u8) -> bool;
fn env_unset(name: *u8) -> bool;
fn env_has(name: *u8) -> bool;
fn process_id() -> i64;
fn process_exit(code: i32) -> void;
fn run_command(cmd: *u8) -> i32;
fn current_dir(buf: *u8, cap: u64) -> bool;
fn change_dir(path: *u8) -> bool;
```

`run_command` вызывает `system` и возвращает код оболочки. `current_dir`
записывает текущий каталог в буфер и возвращает `true` при успехе.

## std/net.dqn

TCP и UDP сокеты IPv4, DNS через `getaddrinfo`, преобразования порядка байт.

```daqn
const NET_AF_INET: i32 = 2;
const NET_SOCK_STREAM: i32 = 1;
const NET_SOL_SOCKET: i32 = 1;
const NET_SO_REUSEADDR: i32 = 2;

type SockAddrIn = packed struct {
    family: u16,
    port: u16,
    addr: u32,
    zero: [u8; 8],
};

type AddrInfo = struct {
    flags: i32,
    family: i32,
    socktype: i32,
    protocol: i32,
    addrlen: u32,
    addr: *u8,
    canonname: *u8,
    next: *AddrInfo,
};

fn htons(x: u16) -> u16;
fn ntohs(x: u16) -> u16;
fn ntohl(x: u32) -> u32;
fn htonl(x: u32) -> u32;
fn net_resolve(host: *u8, out_addr: *u32) -> bool;
fn net_listen(port: u16, backlog: i32 = 16) -> i32;
fn net_listen_ephemeral(out_port: *u16, backlog: i32 = 16) -> i32;
fn net_accept(listener: i32) -> i32;
fn net_connect(host: *u8, port: u16) -> i32;
fn net_connect_addr(addr: u32, port: u16) -> i32;
fn net_connect_host(host: *u8, port: u16) -> i32;
fn net_write(fd: i32, buf: *u8, count: u64) -> i64;
fn net_read(fd: i32, buf: *u8, cap: u64) -> i64;
fn net_read_exact(fd: i32, buf: *u8, count: u64) -> i64;
fn net_close(fd: i32) -> void;
fn net_addr_to_str(addr: u32, buf: *u8, cap: u32) -> bool;
fn net_udp_socket() -> i32;
fn net_udp_bind(port: u16, out_port: *u16) -> i32;
fn net_udp_sendto(fd: i32, buf: *u8, count: u64, host: *u8, port: u16) -> i64;
fn net_udp_recvfrom(fd: i32, buf: *u8, cap: u64, out_addr: *u32, out_port: *u16) -> i64;
fn net_udp_reply_to(fd: i32, buf: *u8, count: u64, addr: u32, port: u16) -> i64;
```

- `net_listen` создаёт TCP-сокет, включает `SO_REUSEADDR`, привязывается к
  порту и переводит сокет в режим прослушивания. Порт 0 выбирает свободный
  порт; фактический порт можно получить через `net_listen_ephemeral` или
  `getsockname`.
- `net_listen_ephemeral` возвращает дескриптор и записывает выбранный порт в
  `out_port`.
- `net_connect` принимает числовой IPv4-адрес в виде строки, `net_connect_host`
  разрешает имя через `net_resolve`, `net_connect_addr` принимает адрес в
  сетевом порядке байт.
- `net_write` отправляет все байты в цикле, `net_read_exact` читает заданное
  число байт до заполнения или ошибки/закрытия.
- `net_addr_to_str` форматирует адрес IPv4 в буфер.
- `net_udp_sendto` разрешает имя хоста через DNS.
- Все функции возвращают отрицательное значение при ошибке сокета, кроме
  явно возвращающих `bool` или `void`.

## std/http.dqn

Минимальный HTTP/1.1-клиент.

```daqn
fn http_status(resp: []u8) -> i32;
fn http_header_end(resp: []u8) -> i64;
fn http_body(resp: []u8) -> []u8;
fn http_request(method: *u8, host: *u8, port: u16, path: *u8, content_type: *u8, body: *u8, resp: *ByteBuf) -> i32;
fn http_get(host: *u8, port: u16, path: *u8, resp: *ByteBuf) -> i32;
fn http_post(host: *u8, port: u16, path: *u8, content_type: *u8, body: *u8, resp: *ByteBuf) -> i32;
```

- `http_get` и `http_post` подключаются к хосту, отправляют запрос с
  `Connection: close` и читают ответ до закрытия соединения в `ByteBuf`.
- Возвращают код состояния HTTP или -1 при ошибке соединения или пустом
  ответе.
- `http_status` разбирает код из строки состояния, `http_header_end` возвращает
  индекс начала разделителя `\r\n\r\n` или -1, `http_body` возвращает срез тела
  после заголовков.
- Функция не поддерживает HTTPS, chunked-кодирование, редиректы и сжатие.

## std/math.dqn

Обёртки над libm, математические константы и алгоритмы повышения точности
плавающих вычислений.

Константы и тип:

```daqn
const MATH_PI: f64 = 3.14159265358979323846;
const MATH_E: f64 = 2.71828182845904523536;
const MATH_TAU: f64 = 6.28318530717958647692;
const MATH_LN2: f64 = 0.69314718055994530942;
const MATH_SQRT2: f64 = 1.41421356237309504880;

type FPair = struct {
    hi: f64,
    lo: f64,
};
```

Функции `f64`:

```daqn
fn sqrt(x: f64) -> f64;
fn sin(x: f64) -> f64;
fn cos(x: f64) -> f64;
fn tan(x: f64) -> f64;
fn asin(x: f64) -> f64;
fn acos(x: f64) -> f64;
fn atan(x: f64) -> f64;
fn atan2(y: f64, x: f64) -> f64;
fn exp(x: f64) -> f64;
fn exp2(x: f64) -> f64;
fn log(x: f64) -> f64;
fn log2(x: f64) -> f64;
fn log10(x: f64) -> f64;
fn pow(x: f64, y: f64) -> f64;
fn fabs(x: f64) -> f64;
fn floor(x: f64) -> f64;
fn ceil(x: f64) -> f64;
fn round(x: f64) -> f64;
fn trunc(x: f64) -> f64;
fn fmod(x: f64, y: f64) -> f64;
fn hypot(x: f64, y: f64) -> f64;
fn cbrt(x: f64) -> f64;
fn log1p(x: f64) -> f64;
fn expm1(x: f64) -> f64;
fn sinh(x: f64) -> f64;
fn cosh(x: f64) -> f64;
fn tanh(x: f64) -> f64;
fn asinh(x: f64) -> f64;
fn acosh(x: f64) -> f64;
fn atanh(x: f64) -> f64;
fn erf(x: f64) -> f64;
fn erfc(x: f64) -> f64;
fn tgamma(x: f64) -> f64;
fn lgamma(x: f64) -> f64;
fn copysign(x: f64, y: f64) -> f64;
fn nextafter(x: f64, y: f64) -> f64;
fn scalbn(x: f64, n: i32) -> f64;
fn ldexp(x: f64, n: i32) -> f64;
fn remainder(x: f64, y: f64) -> f64;
fn nearbyint(x: f64) -> f64;
fn rint(x: f64) -> f64;
fn fma(x: f64, y: f64, z: f64) -> f64;
fn fmin(x: f64, y: f64) -> f64;
fn fmax(x: f64, y: f64) -> f64;
fn ilogb(x: f64) -> i32;
```

Для `f32` доступны варианты `sqrtf`, `sinf`, `cosf`, `tanf`, `asinf`,
`acosf`, `atanf`, `atan2f`, `expf`, `logf`, `fabsf`, `floorf`, `ceilf`,
`roundf`, `truncf`, `fmodf`, `hypotf`, `powf`, `cbrtf`, `log1pf`, `expm1f`,
`sinhf`, `coshf`, `tanhf`, `fmaf`, `copysignf`, `fminf`, `fmaxf`.

Проверка значений и служебные функции:

```daqn
fn math_abs(x: f64) -> f64;
fn math_min(a: f64, b: f64) -> f64;
fn math_max(a: f64, b: f64) -> f64;
fn math_clamp(x: f64, lo: f64, hi: f64) -> f64;
fn math_isnan(x: f64) -> bool;
fn math_isinf(x: f64) -> bool;
fn math_isfinite(x: f64) -> bool;
fn math_sign(x: f64) -> f64;
fn math_ulp(x: f64) -> f64;
fn math_deg2rad(deg: f64) -> f64;
fn math_rad2deg(rad: f64) -> f64;
fn math_lerp(a: f64, b: f64, t: f64) -> f64;
```

Компенсированные алгоритмы:

```daqn
fn math_two_sum(a: f64, b: f64) -> FPair;
fn math_two_diff(a: f64, b: f64) -> FPair;
fn math_quick_two_sum(a: f64, b: f64) -> FPair;
fn math_two_prod(a: f64, b: f64) -> FPair;
fn math_compensated_sum(s: []f64) -> f64;
fn math_compensated_dot(a: []f64, b: []f64) -> f64;
fn math_mean(s: []f64) -> f64;
fn math_population_variance(s: []f64) -> f64;
fn math_sample_variance(s: []f64) -> f64;
```

- `math_two_sum(a, b)` возвращает `FPair { hi, lo }` с точной суммой `hi + lo`.
- `math_two_prod(a, b)` использует `fma` и возвращает точное произведение
  `hi + lo`.
- `math_compensated_sum` реализует алгоритм Неймайера: для `[1e16, 1, -1e16]`
  возвращает `1.0`, тогда как наивная сумма даёт `0.0`.
- `math_compensated_dot` учитывает младшие части произведений через `fma` и
  компенсирует накопление.
- `math_population_variance` и `math_sample_variance` используют два прохода с
  компенсированным средним и компенсированной суммой квадратов отклонений.
- `math_ulp(x)` возвращает расстояние от `x` до следующего представимого
  числа; для `0` возвращает `5e-324`.
- `math_lerp` использует `fma(t, b - a, a)`.

Линкер подключает `-lm` автоматически для программ, собираемых через
`daqn build` и `daqn run`.

## std/checked.dqn

Проверяемые целочисленные операции. Функции с выходным указателем возвращают
`true` при успехе и записывают результат в `out`, либо возвращают `false` без
записи при переполнении, делении на ноль или недопустимом приведении.

```daqn
fn checked_add_i64(a: i64, b: i64, out: *i64) -> bool;
fn checked_sub_i64(a: i64, b: i64, out: *i64) -> bool;
fn checked_mul_i64(a: i64, b: i64, out: *i64) -> bool;
fn checked_div_i64(a: i64, b: i64, out: *i64) -> bool;
fn checked_mod_i64(a: i64, b: i64, out: *i64) -> bool;
fn checked_neg_i64(a: i64, out: *i64) -> bool;
fn checked_abs_i64(a: i64, out: *i64) -> bool;
fn checked_add_u64(a: u64, b: u64, out: *u64) -> bool;
fn checked_sub_u64(a: u64, b: u64, out: *u64) -> bool;
fn checked_mul_u64(a: u64, b: u64, out: *u64) -> bool;
fn checked_div_u64(a: u64, b: u64, out: *u64) -> bool;
fn checked_mod_u64(a: u64, b: u64, out: *u64) -> bool;
fn checked_add_i32(a: i32, b: i32, out: *i32) -> bool;
fn checked_sub_i32(a: i32, b: i32, out: *i32) -> bool;
fn checked_mul_i32(a: i32, b: i32, out: *i32) -> bool;
fn checked_div_i32(a: i32, b: i32, out: *i32) -> bool;
fn checked_add_u32(a: u32, b: u32, out: *u32) -> bool;
fn checked_sub_u32(a: u32, b: u32, out: *u32) -> bool;
fn checked_mul_u32(a: u32, b: u32, out: *u32) -> bool;
fn checked_shl_u64(a: u64, shift: u64, out: *u64) -> bool;
fn checked_shr_u64(a: u64, shift: u64, out: *u64) -> bool;
fn checked_pow_i64(base: i64, exp: u64, out: *i64) -> bool;
fn checked_sum_i64(s: []i64, out: *i64) -> bool;
fn checked_cast_i64_to_i32(x: i64, out: *i32) -> bool;
fn checked_cast_i64_to_u32(x: i64, out: *u32) -> bool;
fn checked_cast_u64_to_i64(x: u64, out: *i64) -> bool;
fn checked_cast_i64_to_u64(x: i64, out: *u64) -> bool;
```

Насыщающие операции:

```daqn
fn sat_add_i64(a: i64, b: i64) -> i64;
fn sat_sub_i64(a: i64, b: i64) -> i64;
fn sat_mul_i64(a: i64, b: i64) -> i64;
fn sat_neg_i64(a: i64) -> i64;
```

Константы `I64_MIN_VALUE`, `I64_MAX_VALUE`, `U64_MAX_VALUE`, `I32_MIN_VALUE`,
`I32_MAX_VALUE`, `U32_MAX_VALUE` задают границы типов.

## std/bigint.dqn

Класс `BigInt`: знаковые целые произвольной точности. Число хранится как знак
и массив 32-битных лимбов little-endian. Копирование значения `BigInt`
копирует дескриптор и разделяет буфер лимбов; для независимой копии
используйте `clone()`, освобождение выполняйте через `free()`.

```daqn
class BigInt {
    fn new() -> BigInt;
    fn from_u64_new(v: u64) -> BigInt;
    fn from_i64_new(v: i64) -> BigInt;
    fn from_u64(self, v: u64) -> void;
    fn from_i64(self, v: i64) -> void;
    fn clone(self) const -> BigInt;
    fn copy_from(self, o: BigInt) -> void;
    fn free(self) -> void;
    fn is_zero(self) const -> bool;
    fn neg(self) -> void;
    fn cmp(self, o: BigInt) const -> i32;
    fn add(self, o: BigInt) -> void;
    fn sub(self, o: BigInt) -> void;
    fn mul(self, o: BigInt) -> void;
    fn mul_small(self, m: u64) -> void;
    fn add_small(self, v: u64) -> void;
    fn div_small_u32(self, d: u32) -> u32;
    fn pow_u64(self, exp: u64) -> void;
    fn to_u64(self, out: *u64) -> bool;
    fn to_i64(self, out: *i64) -> bool;
    fn to_str(self, buf: *u8, cap: u64) -> u64;
}
```

Функции модуля:

```daqn
fn big_from_str(s: *u8) -> BigInt;
fn big_factorial(n: u64) -> BigInt;
fn big_fib(n: u64) -> BigInt;
fn big_pow(base: u64, exp: u64) -> BigInt;
```

- `add`, `sub`, `mul` работают со знаковыми числами произвольной длины;
  `mul_small` и `add_small` умножают и прибавляют 64-битное значение.
- `pow_u64` возводит число в неотрицательную степень.
- `to_str` записывает десятичное представление с завершающим нулём, если
  `cap > длина_без_нуля`, и возвращает длину без нуля.
- `big_from_str` разбирает десятичную строку с необязательным знаком минус.
- `to_u64` и `to_i64` проверяют представимость результата.

## std/raw.dqn

Системные вызовы Linux x86-64 напрямую, без libc.

```daqn
fn sys_write(fd: i64, buf: *u8, count: i64) -> i64;
fn sys_read(fd: i64, buf: *u8, count: i64) -> i64;
fn sys_exit(code: i64) -> void;
fn sys_open(path: *u8, flags: i64, mode: i64) -> i64;
fn sys_close(fd: i64) -> i64;
fn raw_strlen(s: *u8) -> i64;
fn raw_print(s: *u8) -> void;
fn raw_println(s: *u8) -> void;
fn raw_print_u64(x: u64) -> void;
fn raw_print_i64(x: i64) -> void;
fn raw_println_i64(x: i64) -> void;
fn raw_println_u64(x: u64) -> void;
```

Модуль можно использовать в `--freestanding` программах. Номера системных
вызовов соответствуют Linux x86-64: `read` 0, `write` 1, `open` 2, `close` 3,
`exit` 60.


## std/thread.dqn

Потоки POSIX (`pthread_create`, `pthread_join`, `pthread_detach`,
`pthread_self`, `sched_yield`).

```daqn
type Thread = struct {
    handle: u64,
};

type ThreadFn = fn(*u8) -> *u8;

fn thread_spawn(start: fn(*u8) -> *u8, arg: *u8) -> Thread;
fn thread_valid(t: *Thread) -> bool;
fn thread_join(t: *Thread) -> *u8;
fn thread_detach(t: *Thread) -> bool;
fn thread_self() -> u64;
fn thread_yield() -> void;
```

`thread_spawn` возвращает `Thread` с `handle = 0` при ошибке. `thread_join`
возвращает результат `start`, переданный через `return`, и обнуляет
`handle`; `thread_detach` отсоединяет поток. На современных glibc символы
pthread находятся в libc, отдельная `-lpthread` не требуется. API рассчитан на
x86-64 Linux/glibc.

## std/sync.dqn

Примитивы синхронизации POSIX. Каждый объект хранит inline-состояние
`[u64; 8]` (64 байта, выравнивание 8), достаточное для
`pthread_mutex_t`/`pthread_cond_t`/`pthread_rwlock_t`/`pthread_once_t` в
x86-64 glibc.

```daqn
class Mutex {
    fn new() -> Mutex;
    fn lock(self) -> void;
    fn try_lock(self) -> bool;
    fn unlock(self) -> void;
    fn free(self) -> void;
}

class Cond {
    fn new() -> Cond;
    fn wait(self, m: *Mutex) -> void;
    fn signal(self) -> void;
    fn broadcast(self) -> void;
    fn free(self) -> void;
}

class RwLock {
    fn new() -> RwLock;
    fn read_lock(self) -> void;
    fn write_lock(self) -> void;
    fn try_read_lock(self) -> bool;
    fn try_write_lock(self) -> bool;
    fn unlock(self) -> void;
    fn free(self) -> void;
}

class Once {
    fn new() -> Once;
    fn call(self, init: fn() -> void) -> void;
    fn free(self) -> void;
}
```

`Cond::wait` принимает указатель на удерживаемый `Mutex`. Объекты
синхронизации нельзя копировать после инициализации. `Once::call` вызывает
переданную функцию ровно один раз, даже из нескольких потоков.

## std/json.dqn

JSON-дерево, парсер и сериализатор. Числа поддерживаются только целые `i64`;
строки хранятся как C-строки, поддерживаются escape-последовательности
`\" \\ \/ \b \f \n \r \t` и `\uXXXX` с UTF-8 (включая суррогатные
пары), глубина вложенности ограничена `JSON_MAX_DEPTH = 256`.

```daqn
enum JsonTag {
    Null,
    Bool,
    Int,
    String,
    Array,
    Object,
}

class Json { ... }
class JsonParser { ... }

fn json_new_null() -> *Json;
fn json_new_bool(b: bool) -> *Json;
fn json_new_int(v: i64) -> *Json;
fn json_new_string(s: *u8) -> *Json;
fn json_new_array() -> *Json;
fn json_new_object() -> *Json;
fn json_free(v: *Json) -> void;

fn json_type(v: *Json) -> i64;
fn json_i64(v: *Json) -> i64;
fn json_i64_checked(v: *Json, out: *i64) -> bool;
fn json_bool(v: *Json) -> bool;
fn json_str(v: *Json) -> *u8;
fn json_len(v: *Json) -> i64;
fn json_at(v: *Json, index: i64) -> *Json;
fn json_key(v: *Json, index: i64) -> *u8;
fn json_get(v: *Json, key: *u8) -> *Json;
fn json_array_push(v: *Json, item: *Json) -> bool;
fn json_object_set(v: *Json, key: *u8, val: *Json) -> bool;
fn json_parse(s: *u8) -> *Json;
fn json_stringify(v: *Json, out: *StrBuf) -> void;
```

`json_parse` возвращает `null` при синтаксической ошибке; JSON-литерал `null`
возвращает узел с `JsonTag.Null`. `json_free` рекурсивно освобождает дерево.
`json_object_set` заменяет существующий ключ (освобождая старое значение).
Порядок ключей сохраняется при разборе и сериализации; дубликаты ключей
сохраняются в списке, а `json_get`/`json_object_set` работают с первым
совпадением. Дробные и экспоненциальные числа, а также `\u0000` и одиночные
суррогаты отклоняются как ошибка.


## std/string.dqn

Класс `String`: владеющая строка с буфером `*u8`, длиной и ёмкостью, всегда
завершённым нулём.

```daqn
class String {
    fn new() -> String;
    fn with_capacity(cap: u64) -> String;
    fn from_cstr(s: *u8) -> String;
    fn dup(self) const -> String;
    fn len(self) const -> u64;
    fn capacity(self) const -> u64;
    fn cstr(self) const -> *u8;
    fn is_empty(self) const -> bool;
    fn push_byte(self, b: u8) -> void;
    fn push_str(self, s: *u8) -> void;
    fn append(self, other: *String) -> void;
    fn concat(self, other: *String) -> String;
    fn clear(self) -> void;
    fn reserve(self, extra: u64) -> void;
    fn free(self) -> void;
    fn slice(self, lo: u64, hi: u64) const -> []u8;
    fn find(self, needle: *u8) const -> i64;
    fn starts_with(self, prefix: *u8) const -> bool;
    fn eq_cstr(self, s: *u8) const -> bool;
    fn to_i64(self) const -> i64;
    fn set(self, s: *u8) -> void;
}
```

`cap` включает завершающий ноль. `dup` создаёт независимую копию; `append`
корректно обрабатывает `other == self` через временную копию. `slice`
возвращает срез в буфер строки (становится висячим после изменения или
`free`), границы обрезаются по длине. `to_i64` использует `parse_i64`:
нечисловая строка даёт `0`, переполнение не проверяется. Значение `String`
можно копировать, но буфер разделяется, поэтому освобождать нужно один раз;
для независимой копии используйте `dup`.


## std/fixed.dqn

Детерминированная арифметика с фиксированной точкой Q16.16 (`i64`, 16 дробных битов).

```daqn
const FIX_SHIFT: i64 = 16;
const FIX_ONE: i64 = 65536;
const FIX_PI: i64 = 205887;
const FIX_HALF_PI: i64 = 102944;
const FIX_TWO_PI: i64 = 411775;

fn fix_from_int(x: i64) -> i64;
fn fix_from_f64(x: f64) -> i64;
fn fix_to_f64(a: i64) -> f64;
fn fix_floor(a: i64) -> i64;
fn fix_ceil(a: i64) -> i64;
fn fix_round(a: i64) -> i64;
fn fix_add(a: i64, b: i64) -> i64;
fn fix_sub(a: i64, b: i64) -> i64;
fn fix_neg(a: i64) -> i64;
fn fix_abs(a: i64) -> i64;
fn fix_mul(a: i64, b: i64) -> i64;
fn fix_div(a: i64, b: i64) -> i64;
fn fix_lerp(a: i64, b: i64, t: i64) -> i64;
fn fix_clamp(x: i64, lo: i64, hi: i64) -> i64;
fn fix_min(a: i64, b: i64) -> i64;
fn fix_max(a: i64, b: i64) -> i64;
fn fix_sqrt(a: i64) -> i64;
fn fix_sin(a: i64) -> i64;
fn fix_cos(a: i64) -> i64;
```

`fix_mul` и `fix_div` работают в 64-битной арифметике; `fix_div` при нуле
возвращает 0. `fix_sqrt` использует целочисленный метод Ньютона, `fix_sin` и
`fix_cos` используют редукцию аргумента и ряд Тейлора. Подходит для детерминированной
физики и игровой логики.

## std/image.dqn

Программный RGBA8888-буфер и сохранение изображений.

```daqn
class Image {
    fn new(width: i64, height: i64) -> Image;
    fn free(self) -> void;
    fn width(self) const -> i64;
    fn height(self) const -> i64;
    fn data_ptr(self) const -> *u8;
    fn clear(self, r: u8, g: u8, b: u8, a: u8) -> void;
    fn set_pixel(self, x: i64, y: i64, r: u8, g: u8, b: u8, a: u8) -> void;
    fn get_pixel(self, x: i64, y: i64, out_r: *u8, out_g: *u8, out_b: *u8, out_a: *u8) -> void;
    fn blend_pixel(self, x: i64, y: i64, r: u8, g: u8, b: u8, a: u8) -> void;
    fn fill_rect(self, x: i64, y: i64, w: i64, h: i64, r: u8, g: u8, b: u8, a: u8) -> void;
    fn draw_line(self, x0: i64, y0: i64, x1: i64, y1: i64, r: u8, g: u8, b: u8, a: u8) -> void;
    fn draw_circle(self, cx: i64, cy: i64, radius: i64, r: u8, g: u8, b: u8, a: u8) -> void;
    fn draw_triangle(self, x0: i64, y0: i64, x1: i64, y1: i64, x2: i64, y2: i64, r: u8, g: u8, b: u8, a: u8) -> void;
    fn blit(self, src: *Image, dx: i64, dy: i64) -> void;
    fn save_ppm(self, path: *u8) -> bool;
    fn save_bmp(self, path: *u8) -> bool;
    fn save_tga(self, path: *u8) -> bool;
}
```

Пиксели хранятся как RGBA. `get_pixel` вне границ возвращает нули;
`blend_pixel`, `fill_rect`, линии, круг, треугольник и `blit` поддерживают
clipping и alpha-over. `draw_line` использует Брезенхем, `draw_triangle` использует
целочисленные барыцентрические edge-функции. `save_ppm` пишет P6 RGB,
`save_bmp` пишет 24-битный BMP (bottom-up BGR с padding), `save_tga` пишет
несжатый 24-битный TGA (top-left).


## std/vecmath.dqn

Игровая и графическая математика: векторы, матрицы 4x4, кватернионы, AABB,
лучи, шум. Матрицы column-major, как в OpenGL: элемент `(row, col)` хранится в
`m[col * 4 + row]`, трансляция в `m[12..14]`, векторы-столбцы `p' = M * p`.

```daqn
type Vec2 = struct { x: f64, y: f64 };
type Vec3 = struct { x: f64, y: f64, z: f64 };
type Vec4 = struct { x: f64, y: f64, z: f64, w: f64 };
type Mat4 = struct { m: [f64; 16]; };
type Quat = struct { x: f64, y: f64, z: f64, w: f64 };
type AABB = struct { min: Vec3, max: Vec3 };
type Ray = struct { origin: Vec3, dir: Vec3 };
```

- Утилиты: `clamp`, `lerp`, `deg2rad`, `rad2deg`.
- Vec2/3/4: `vec2`, `vec3`, `vec4`, `vec2_zero`/`vec3_zero`/`vec4_zero`,
  `vecN_add`, `vecN_sub`, `vecN_scale`, `vecN_dot`, `vecN_length`,
  `vecN_normalize`, `vecN_lerp`, `vecN_distance`; для Vec3 дополнительно
  `vec3_neg`, `vec3_cross`.
- Mat4: `mat4_zero`, `mat4_identity`, `mat4_get(m, row, col)`,
  `mat4_multiply`, `mat4_mul_vec4`, `mat4_transform_point`,
  `mat4_transform_vector`, `mat4_project`, `mat4_translate`, `mat4_scale`,
  `mat4_rotate_x/y/z`, `mat4_perspective`, `mat4_ortho`, `mat4_look_at`.
  `perspective`/`ortho` дают OpenGL clip-space `z in [-1, 1]`.
- Quat: `quat_identity`, `quat_normalize`, `quat_from_axis_angle`,
  `quat_multiply`, `quat_rotate_vec3`, `quat_to_mat4`.
- AABB: `aabb`, `aabb_contains`, `aabb_intersects`, `aabb_center`.
- Ray: `ray`, `ray_intersect_sphere(r, center, radius) -> f64`,
  `ray_intersect_aabb(r, box) -> f64`,
  `ray_intersect_plane(r, normal, plane_d) -> f64`; возвращают параметр `t`
  вдоль `dir` или `-1.0` при промахе.
- Шум: `hash_u64`, `hash2(x, y)`, `hash3(x, y, z)` в `[0,1)`, `smoothstep`,
  `value_noise2`, `value_noise3` (трилинейная интерполяция со smoothstep).

Нормализация нулевого вектора возвращает нулевой вектор, нулевого
кватерниона возвращает единичный. `ray_intersect_aabb` при старте внутри возвращает
`0.0`; почти параллельные плоскости/оси обрабатываются без деления на ноль.


## std/test.dqn

Лёгкие утверждения и счётчики для тестов на daqn.

```daqn
fn test_reset() -> void;
fn test_checks() -> i64;
fn test_failures() -> i64;
fn test_fail(msg: *u8) -> void;
fn test_ok(msg: *u8) -> void;
fn assert_true(cond: bool, msg: *u8) -> void;
fn assert_false(cond: bool, msg: *u8) -> void;
fn assert_eq_i64(actual: i64, expected: i64, msg: *u8) -> void;
fn assert_eq_u64(actual: u64, expected: u64, msg: *u8) -> void;
fn assert_eq_bool(actual: bool, expected: bool, msg: *u8) -> void;
fn assert_eq_f64(actual: f64, expected: f64, msg: *u8) -> void;
fn assert_near_f64(actual: f64, expected: f64, eps: f64, msg: *u8) -> void;
fn assert_eq_cstr(actual: *u8, expected: *u8, msg: *u8) -> void;
fn assert_nonnull(p: *u8, msg: *u8) -> void;
fn assert_null(p: *u8, msg: *u8) -> void;
fn test_summary() -> i64;
```

Проваленная проверка печатает `expected ...: FAIL: сообщение` и увеличивает
счётчик ошибок; `test_summary` печатает `checks=N failures=M` и возвращает
число ошибок. Полезно для тестов будущего self-hosted компилятора.


## std/result.dqn

Обобщённые `Option<T>` и `Result<T, E>` без исключений. Внутри хранятся
`has: bool` и поля значения/ошибки; для нулевой инициализации агрегатов
используется `calloc`.

```daqn
class Option<T> {
    has: bool,
    value: T,
    fn some(v: T) -> Option<T>;
    fn none() -> Option<T>;
    fn is_some(self) const -> bool;
    fn is_none(self) const -> bool;
    fn unwrap_or(self, fallback: T) -> T;
    fn unwrap_or_else(self, f: fn() -> T) -> T;
    fn map<U>(self, f: fn(T) -> U) -> Option<U>;
    fn and_then<U>(self, f: fn(T) -> Option<U>) -> Option<U>;
}
fn some<T>(v: T) -> Option<T>;
fn none<T>() -> Option<T>;

class Result<T, E> {
    has: bool,
    value: T,
    error: E,
    fn ok(v: T) -> Result<T, E>;
    fn err(e: E) -> Result<T, E>;
    fn is_ok(self) const -> bool;
    fn is_err(self) const -> bool;
    fn unwrap_or(self, fallback: T) -> T;
    fn unwrap_or_else(self, f: fn(E) -> T) -> T;
    fn map<U>(self, f: fn(T) -> U) -> Result<U, E>;
    fn map_err<F>(self, f: fn(E) -> F) -> Result<T, F>;
    fn and_then<U>(self, f: fn(T) -> Result<U, E>) -> Result<U, E>;
}
fn ok<T, E>(v: T) -> Result<T, E>;
fn err<T, E>(e: E) -> Result<T, E>;
```

`unwrap_or_else` в `Result` получает ошибку и возвращает значение типа `T`.
`and_then` в `Option`/`Result` передаёт значение в функцию, возвращающую
новый `Option`/`Result`. Для колбэков используются `fn(...)`-указатели или
незахватывающие лямбды; захватывающие замыкания требуют типа `closure(...)`.


## std/path.dqn

Работа с путями (строки-владельцы `String`):
```daqn
fn path_join(a: *u8, b: *u8) -> String;
fn path_dirname(p: *u8) -> String;
fn path_basename(p: *u8) -> String;
fn path_extension(p: *u8) -> String;
fn path_stem(p: *u8) -> String;
fn path_normalize(p: *u8) -> String;
fn path_is_absolute(p: *u8) -> bool;
fn path_exists(p: *u8) -> bool;
```
`path_join` при абсолютном `b` возвращает `b`; `extension` не включает точку и
пуст для скрытых файлов без расширения; `normalize` схлопывает `//`, `.`, `..`
без выхода за корень; `path_exists` проверяет через `access(F_OK)`.

## std/args.dqn

Разбор аргументов командной строки:
```daqn
class Args {
    fn new(argc: i32, argv: **u8) -> Args;
    fn count(self) const -> i64;
    fn get(self, i: i64) const -> *u8;
    fn has_flag(self, name: *u8) const -> bool;
    fn value_of(self, name: *u8) const -> *u8;
    fn positional_count(self) const -> i64;
    fn positional(self, index: i64) const -> *u8;
}
```
`count`/`get`/`positional` работают с пользовательскими аргументами без
`argv[0]`. `has_flag`/`value_of` понимают `--name`, `-n`, `--name=value`,
`--name value`, `-n=value`; разбор останавливается на `--`. Для булевых флагов
перед позиционным аргументом используйте `--` или `--name=value`, так как
`Args` не ведёт реестр опций с обязательным значением.


## std/fileio.dqn

Удобное чтение/запись файлов целиком через `File` и владеющую `String`.

```daqn
fn file_read_string_checked(path: *u8, out: *String) -> bool;
fn file_read_string(path: *u8) -> String;
fn file_write_string(path: *u8, s: *String) -> bool;
fn file_append_string(path: *u8, s: *String) -> bool;
fn file_write_cstr(path: *u8, s: *u8) -> bool;
fn file_copy(src: *u8, dst: *u8) -> bool;
```

`file_read_string_checked` возвращает `false` при ошибке открытия и не меняет
`*out`; `file_read_string` при ошибке возвращает пустую строку.
`file_write_string` перезаписывает файл, `file_append_string` дописывает в
конец, `file_copy` копирует содержимое целиком.


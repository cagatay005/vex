# vex

**Zero-ingestion SIMD + JIT-regex analitik motoru.**

vex, gigabaytlarca ham log, JSONL veya ikili telemetri dosyasını hiçbir veritabanına yüklemeden
doğrudan diskten sorgulayan bir C++ komut satırı aracıdır. Hedef: `ripgrep` hızında tarama,
`DuckDB` tarzı analitik özetler.

```sh
vex "SELECT service, COUNT(*), AVG(latency_ms)
     FROM 'app.jsonl'
     WHERE msg =~ 'ERR_[0-9]+'
     GROUP BY service"
```

## Temel fikirler

- **Sıfır kurulum / doğrudan okuma:** Dosya `mmap` ile belleğe haritalanır; kopyalama ve
  içe aktarma adımı yoktur.
- **Tembel ayrıştırma:** Satırdaki tüm alanlar değil, yalnızca sorguda geçen alanlar
  AVX2 ile ayıklanır.
- **JIT regex:** `msg =~ "ERR_[0-9]+"` gibi desenler yorumlanmaz; çalışma anında x86-64
  makine koduna derlenir.
- **Vektörleştirilmiş yürütme:** Filtrelenen veri bloklar halinde işlenir; `GROUP BY`,
  `COUNT`, `SUM`, `AVG`, `MIN`, `MAX` özetleri bu bloklar üzerinde hesaplanır.

## Durum

Proje adım adım geliştiriliyor. Aşamalar ve her aşamanın kapsamı için
[docs/ROADMAP.md](docs/ROADMAP.md) dosyasına bakın.

## Şu an çalışanlar (Aşama 1)

```sh
vex count [--stats] [--isa=scalar|sse2|avx2] <dosya>...   # satır sayısı
vex cpu                                                 # algılanan / etkin SIMD seviyesi
```

`VEX_ISA=sse2 vex count ...` ortam değişkeniyle de çekirdek seçilebilir.

### İlk ölçüm

1 GiB sentetik JSONL (7,56 milyon satır), sıcak sayfa önbelleği, 2 çekirdekli Linux VM,
5 denemenin en iyisi (`bench/bench_count.sh`):

| araç        | süre (ms) | GiB/s |
|-------------|----------:|------:|
| `wc -l`     | 155       | 6.45  |
| vex/scalar  | 623       | 1.61  |
| vex/sse2    | 126       | 7.94  |
| vex/avx2    | 101       | 9.90  |

Süreye `mmap` sayfa hatalarının maliyeti de dahildir. Scalar yol x86-64 tabanında `popcnt`
komutu olmadan derlendiği için yavaştır; bu yol yalnızca referans ve SIMD'siz CPU'lar içindir.

## Derleme

Gereksinimler: Linux x86-64 (Windows'ta WSL2), GCC 11+ veya Clang 14+, CMake 3.20+.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Test verisi üretmek ve ölçmek için:

```sh
python3 tools/gen_logs.py --size 1G --out data/app_1g.jsonl
bench/bench_count.sh data/app_1g.jsonl
```

## Dizin yapısı

```
include/vex/   açık arayüzler (io, simd, scan)
src/           uygulama ve CLI
tests/         bağımlılıksız test altyapısı ve testler
tools/         veri üreteçleri
bench/         ölçüm betikleri
docs/          yol haritası ve tasarım notları
```

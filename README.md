# vex

**Zero-ingestion SIMD + JIT-regex analitik motoru.**

vex, gigabaytlarca ham log, JSONL veya ikili telemetri dosyasını hiçbir veritabanına
yüklemeden doğrudan diskten SQL ile sorgulayan bir C++20 komut satırı aracıdır.

```sh
vex "SELECT service, COUNT(*) AS n, AVG(latency_ms)
     FROM 'app.jsonl'
     WHERE level = 'ERROR' AND msg =~ 'ERR_[0-9]+ time(out)?'
     GROUP BY service ORDER BY n DESC LIMIT 5"
```

```
service      n  AVG(latency_ms)
-------  -----  ---------------
auth     17127      2520.037666
notify   17098      2508.522462
storage  17050      2517.529233
billing  16992      2523.051693
orders   16980      2523.484792
(5 rows)
```

## Nasıl çalışır

- **Sıfır kurulum, doğrudan okuma:** Dosya `mmap` ile belleğe haritalanır. İçe aktarma,
  indeks veya kopya yoktur.
- **Önce metin, sonra JSON:** WHERE'deki AND koşullarından satırda bulunması zorunlu bir
  literal çıkarılır (`level = 'ERROR'` → `ERROR`). Bu literal tüm dosyada AVX2 ile aranır
  ve yalnızca isabet olan satırlar ayrıştırılır (ripgrep'in yaklaşımı). JSON kaçış
  karakteri içeren satırlar her zaman aday sayıldığı için `\u0045RROR` gibi yazımlar
  da kaçırılmaz.
- **Tembel ayrıştırma:** Bir satırın tamamı ayrıştırılmaz. Önce yalnızca WHERE'in
  ihtiyaç duyduğu alanlar okunur. Satır filtreyi geçerse diğer alanlar okunur. Gereken
  son alan bulununca ayrıştırma durur, aradaki değerler SIMD taramayla atlanır.
- **JIT regex:** `=~` desenleri parser → Thompson NFA → DFA zinciriyle derlenir. DFA da
  çalışma anında x86-64 makine koduna çevrilir. Bellek W^X kuralına uyar: önce yazılır,
  sonra çalıştırılabilir yapılır. Desenin zorunlu literali önce SIMD ile aranır.
- **Vektörleştirilmiş yürütme:** Kayıtlar 1024'lük bloklar halinde işlenir. WHERE üç
  değerli mantıkla (true/false/NULL) bit maskeleri üzerinde hesaplanır. Sayısal
  karşılaştırmalar AVX2 ile bir sütun üzerinde yapılır, aggregate'ler sütun sütun
  güncellenir.
- **Paralellik:** Dosya satır sınırlarında parçalara bölünür ve tüm çekirdeklerde
  taranır. Kısmi sonuçlar girdi sırasıyla birleştirilir. SUM/AVG tam yuvarlanmış
  toplamla (Shewchuk) hesaplandığı için sonuç, iş parçacığı sayısından bit düzeyinde
  bağımsızdır.

## Ölçüm (özet)

1 GiB sentetik JSONL (7,56 milyon satır), 2 çekirdek, sıcak sayfa önbelleği, 3
denemenin en iyisi. Tüm araçların cevapları aynı:

| soru | vex | ripgrep | DuckDB `read_json_auto` |
|---|---:|---:|---:|
| `level = 'ERROR'` olan satır sayısı | **0,18 s** | 0,25 s | 1,16 s |
| `msg =~ 'ERR_(5[0-9]+\|1337) time'` sayısı | 0,25 s | **0,21 s** | 1,37 s |
| `status >= 500` için servis bazında COUNT + AVG | **0,58 s** | yapamaz | 1,42 s |

ripgrep metin arar; vex aynı hızda JSON alan anlamıyla çalışır ve analitik sorgu da
yapar. Ayrıntılar ve jq ölçümleri: [docs/BENCHMARKS.md](docs/BENCHMARKS.md).

## Kurulum

Gereksinimler: x86-64 işlemci, CMake 3.20+, C++20 derleyici (GCC 11+, Clang 14+ veya
MSVC 2022). AVX2 yoksa SSE2 ve skaler yollar otomatik kullanılır.

**Linux / WSL**

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
sudo cmake --install build   # isteğe bağlı: /usr/local/bin/vex
```

**Windows (Visual Studio 2022, "x64 Native Tools" komut istemi)**

```bat
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
build\src\Release\vex.exe --version
```

**Linux'tan Windows için çapraz derleme (MinGW-w64)**

```sh
cmake -S . -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-win -j      # build-win/src/vex.exe, bağımlılıksız
```

## Kullanım

```sh
vex [seçenekler] "<sorgu>"
vex explain "<sorgu>"          # planı, alan slotlarını, JIT/DFA ve ön filtreleri gösterir
vex count <dosya>...           # SIMD satır sayımı
vex cpu                        # algılanan SIMD seviyesi
```

| seçenek | anlamı |
|---|---|
| `-o, --output=table\|csv\|json\|jsonl` | çıktı biçimi (varsayılan `table`) |
| `--format=jsonl\|lines` | girdi biçimini zorla |
| `--engine=row\|vector` | yürütme motoru (varsayılan `vector`; `row` referans motordur) |
| `-j, --threads=N` | iş parçacığı sayısı (0 = tüm çekirdekler) |
| `--isa=scalar\|sse2\|avx2` | SIMD seviyesini zorla |
| `--stats` | taranan bayt, satır, eşleşme ve hız bilgisini stderr'e yaz |

Ortam değişkenleri: `VEX_ISA=sse2` SIMD seviyesini seçer, `VEX_JIT=0` JIT'i kapatır
(DFA yorumlayıcısı kullanılır).

### Örnekler

```sh
# ripgrep gibi: eşleşen ham satırlar
vex -o jsonl "SELECT _line FROM 'app.jsonl' WHERE msg =~ '(?i)timeout' LIMIT 20"

# iç içe alanlar ve NULL kontrolü
vex "SELECT http.path, COUNT(*) FROM 'api.jsonl' WHERE http.status >= 500 AND user IS NOT NULL
     GROUP BY http.path ORDER BY 2 DESC LIMIT 10"

# düz metin loglar: tek alan `line`
vex "SELECT COUNT(*) FROM 'access.log' WHERE line =~ '\" 5[0-9][0-9] '"

# ikili telemetri (şema: sensors.bin.schema)
vex "SELECT sensor, AVG(temp), MAX(temp) FROM 'sensors.bin' WHERE status = 2 GROUP BY sensor"

# CSV olarak dışarı aktar
vex -o csv "SELECT ts, service, latency_ms FROM 'app.jsonl' WHERE latency_ms > 1000" > slow.csv
```

Sorgu dilinin tamamı (tipler, NULL kuralları, regex sözdizimi, ikili şema biçimi):
[docs/QUERY.md](docs/QUERY.md).

## Girdi biçimleri

| biçim | seçilme | alanlar |
|---|---|---|
| JSONL | `.jsonl`, `.ndjson`, `.json` veya `FORMAT jsonl` | JSON anahtarları, iç içe yollar `a.b.c`, tüm satır `_line` |
| düz metin | diğer uzantılar veya `FORMAT lines` | `line` |
| ikili | `.bin` veya `FORMAT binary [SCHEMA 'yol']` | şemadaki alanlar (varsayılan şema: `<dosya>.schema`) |

## Doğruluk nasıl sağlanıyor

Her hızlı yol, basit bir referansla otomatik olarak karşılaştırılır:

- **Vektör motoru ↔ satır motoru** ve **1/2/3/7 iş parçacığı ↔ tek iş parçacığı:**
  Rastgele üretilmiş binlerce sorgu, kaçışlı, bozuk ve CRLF satırlar içeren rastgele
  veride çalıştırılır. Çıktılar bayt bayt aynı olmalıdır.
- **JIT ↔ DFA ↔ NFA ↔ std::regex:** Rastgele desen ve metinlerle karşılaştırılır.
- **AVX2 çekirdekleri ↔ skaler çekirdekler:** Rastgele tamponlarda, hizalama ve uzunluk
  kenar durumlarıyla karşılaştırılır.
- **JSON çıkarıcı:** Rastgele bozulmuş satırlarla AddressSanitizer altında denenir.
- **Tam toplam:** Python `math.fsum` ile bit düzeyinde aynıdır.
- **Mutasyon testleri:** Kasıtlı sokulan hataların karşılaştırma testlerinde
  yakalandığı doğrulanmıştır.
- **CI:** GCC ve Clang ile ASan/UBSan, TSan, Windows MSVC ve MinGW derlemesi.

## Bilinen sınırlar

- Yalnızca x86-64 için yazıldı. JIT x86-64 kodu üretir; SIMD dosyaları x86 intrinsics kullanır.
- Girdi bir dosya olmalı; stdin ve boru (pipe) desteklenmiyor (`mmap` gerekir).
- Regex: geri başvuru (backreference), lookaround ve `\b` yok. `^`/`$` yalnızca desenin
  (veya en üst düzey bir alternatifin) başında/sonunda kullanılabilir. `.` bir UTF-8
  karakterine, `\w \d \s` yalnızca ASCII'ye karşılık gelir.
- `ORDER BY` ve tablo çıktısı sonuçları bellekte toplar. Çok büyük çıktılar için
  `LIMIT` veya `-o csv` kullanın.
- 2^53'ten büyük 64 bit tamsayılar double'a çevrilirken hassasiyet kaybeder.
- `--stats` içindeki bozuk satır sayısı yalnızca okunan satırları kapsar. Ön filtrenin
  hiç okumadığı satırlar sayılmaz.

## Dizin yapısı

```
include/vex/   arayüzler: io, simd, scan, json, query, regex, jit, exec, util
src/           uygulama ve CLI
tests/         bağımlılıksız test altyapısı, birim ve karşılaştırma testleri
tools/         JSONL ve ikili telemetri üreteçleri
bench/         satır sayımı, regex motorları, sorgu motorları, araç karşılaştırması
docs/          sorgu dili, mimari, ölçümler, yol haritası
cmake/         MinGW-w64 araç zinciri dosyası
```

Mimari ayrıntıları: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

<p align="center"><a href="README.md">English</a> | <b>Türkçe</b></p>

<p align="center">
  <img src="docs/assets/banner.tr.svg" alt="vex: logları yükleme, doğrudan sorgula" width="100%">
</p>

<p align="center">
  <a href="https://github.com/cagatay005/vex/actions/workflows/ci.yml"><img src="https://github.com/cagatay005/vex/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
  <img src="https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white" alt="C++20">
  <img src="https://img.shields.io/badge/platform-Windows%20%7C%20Linux-0b1020" alt="Windows | Linux">
  <img src="https://img.shields.io/badge/SIMD-AVX2-338ced" alt="AVX2">
  <img src="https://img.shields.io/badge/regex-JIT%20%E2%86%92%20x86--64-e76624" alt="JIT regex">
  <img src="https://img.shields.io/badge/ba%C4%9F%C4%B1ml%C4%B1l%C4%B1k-yok-00a888" alt="Bağımlılık yok">
  <a href="https://github.com/cagatay005/vex/releases/latest"><img src="https://img.shields.io/github/v/release/cagatay005/vex?label=s%C3%BCr%C3%BCm" alt="Son sürüm"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/lisans-MIT-blue" alt="Lisans: MIT"></a>
</p>

**Ham log dosyalarında SQL, içeri aktarmadan.** vex, gigabaytlarca JSONL, CSV, düz metin
veya ikili telemetri dosyasını doğrudan diskten sorgulayan tek dosyalık bir programdır.

```console
$ vex "SELECT service, COUNT(*) AS errors, MAX(latency_ms) AS slowest
       FROM 'app_1g.jsonl' WHERE level = 'ERROR'
       GROUP BY service ORDER BY errors DESC LIMIT 3"
service  errors  slowest
-------  ------  -------
notify    85692  4999.95
storage   85431     5000
billing   85415  4999.98
(3 rows)
```

Bu sorgu iki çekirdekte 7,6 milyon satırı 0,2 saniyede tarıyor. 16 iş parçacıklı bir Windows
11 bilgisayarında 5 GB'lık dosyada benzer bir sorgu, dosya bellekteyken 0,6-0,7 saniye sürüyor.

## Kurulum

**Windows** (PowerShell)

```powershell
irm https://raw.githubusercontent.com/cagatay005/vex/main/install.ps1 | iex
```

**Linux** (x86-64)

```sh
curl -fsSL https://raw.githubusercontent.com/cagatay005/vex/main/install.sh | sh
```

Betikler son sürümü indirir, SHA-256 özetini doğrular ve tek dosya kopyalar; yönetici izni
gerekmez. İstersen [kendin indirebilir](https://github.com/cagatay005/vex/releases/latest) ya da
[kaynaktan derleyebilirsin](#kaynaktan-derleme).

## Denenecek üç şey

```sh
# birçok JSONL dosyası birden
vex "SELECT level, COUNT(*) FROM 'logs/*.jsonl' GROUP BY level"

# sütun adlarıyla CSV; Excel'in ; ayraçlı dosyaları da olur
vex "SELECT city, SUM(amount) AS total FROM 'sales.csv' GROUP BY city ORDER BY total DESC"

# boru: '-' standart girdidir
zcat app.jsonl.gz | vex "SELECT * FROM '-' WHERE msg =~ 'timeout|reset' LIMIT 10"
```

## Ne kadar hızlı?

<p align="center">
  <img src="docs/assets/benchmark.tr.svg" alt="1 GiB ham JSONL, vex, DuckDB ve Polars için saniye: servis başına hata 0,18, 1,34, 1,99; regex 0,17, 1,23, 2,08; ilk 5 0,53, 1,03, 1,80; farklı kullanıcı 0,71, 1,12, 1,83; seviye ortalaması 0,73, 1,18, 1,83" width="100%">
</p>

Bütün cevaplar karşılaştırıldı ve aynı çıktı. Süreler dosya bellekteyken ölçüldü; diskten
okunurken hızı disk belirler. Sorguların tam hali ve ortam
[docs/tr/BENCHMARKS.md](docs/tr/BENCHMARKS.md) içinde; ölçümü
[bench/engines.py](bench/engines.py) ile tekrarlayabilirsin.

**Ne zaman başka araç kullanmalı:** Aynı veriyi defalarca sorgulayacaksan
[DuckDB](https://duckdb.org)'ye aktar. Bu dosyayı yaklaşık 2 saniyede alır, sonra bu
sorguların çoğunu 0,1 saniyenin altında cevaplar. vex'te ayrıca join, alt sorgu ve pencere
fonksiyonu yok ve yalnızca x86-64'te çalışır.

## Neden vex?

| özellik | ne yapar |
|---|---|
| **Sıfır kurulum** | Dosya olduğu yerde, doğrudan diskten sorgulanır. İçe aktarma, şema tanımı ve indeks gerekmez; `vex.exe` tek dosya. |
| **Önce metin, sonra JSON** | `level = 'ERROR'` koşulundaki `ERROR` tüm dosyada AVX2 ile aranır; isabetsiz satırlar hiç ayrıştırılmaz. |
| **Tembel ayrıştırma** | Satırın yalnızca sorgunun istediği alanları okunur, son alan bulununca ayrıştırma durur. |
| **JIT regex** | `msg =~ 'ERR_5[0-9]{2}'` deseni NFA → DFA → **x86-64 makine kodu** olarak derlenip çalıştırılır. |
| **Vektörleştirilmiş SQL** | `WHERE`, `GROUP BY`, `HAVING`, `DISTINCT`, `COUNT/SUM/AVG/MIN/MAX`, `ORDER BY`, `LIMIT`; 1024'lük bloklar, bit maskeli üç değerli mantık. |
| **Tüm çekirdekler** | Dosya satır sınırlarında parçalanır. Sonuç iş parçacığı sayısından bit düzeyinde bağımsızdır. |
| **Hatasızlık öncelikli** | Her hızlı yol, basit bir referans motorla rastgele sorgularla karşılaştırılır. |

## Bir sorgunun yolculuğu

<p align="center">
  <img src="docs/assets/pipeline.tr.svg" alt="7.564.147 satırdan 1.058.959 aday, 633.808 ayrıştırılan satır, 256.087 eşleşme ve 5 sonuç satırı" width="100%">
</p>

`level = 'ERROR' AND msg =~ 'ERR_5[0-9]{2}'` koşullu bir sorguda satırların **%92'si JSON
ayrıştırıcısına hiç girmiyor**. Bu kısayol güvenli: JSON'da bir metin değeri ancak kaçış karakteriyle (`\u0045RROR` gibi) farklı
yazılabilir ve her kaçış ters bölüyle başlar. Bu yüzden ters bölü içeren satırlar her
zaman tam olarak değerlendirilir. Ayrıntılar: [docs/tr/ARCHITECTURE.md](docs/tr/ARCHITECTURE.md).

`vex explain` planı, okunan alanları, ön filtreleri ve regex'in hangi motorla
çalışacağını gösterir:

<p align="center">
  <img src="docs/assets/windows-explain.png" alt="vex explain çıktısı: JIT ile derlenmiş 486 baytlık x86-64 kodu, 8 durumlu DFA ve ön filtreler" width="100%">
</p>

Bu desen için JIT'in ürettiği gerçek makine kodunun başı. Her DFA durumu bir kod
bloğudur:

```asm
; durum 0: henüz eşleşen bir şey yok
 b:  cmp    r8, r9                ; metin bitti mi?
 e:  jae    0x1e0                 ;   evet → eşleşme yok (return 0)
14:  movzx  eax, BYTE PTR [r8]    ; sıradaki baytı oku
18:  inc    r8
1b:  cmp    eax, 0x45             ; 'E'den küçük mü?
20:  jb     0xb                   ;   evet → durum 0'da kal
26:  cmp    eax, 0x46             ; 'E' mi?
2b:  jb     0x36                  ;   evet → durum 1 ("E" görüldü)
31:  jmp    0xb                   ; değilse durum 0
```

## İndir

Hazır ikili dosyalar [Releases sayfasında](https://github.com/cagatay005/vex/releases/latest). İkisi de tek, statik bağlanmış
birer dosya; kurulum gerektirmez:

| platform | dosya | kullanım |
|---|---|---|
| Windows x64 | `vex-<sürüm>-windows-x86_64.zip` | zip'i aç, PowerShell'de `.\vex.exe` ile çalıştır |
| Linux x86-64 | `vex-<sürüm>-linux-x86_64.tar.gz` | `tar -xzf` ile aç, `./vex` ile çalıştır (her dağıtımda) |

Aynı sayfadaki `SHA256SUMS.txt` iki dosyanın sağlama toplamlarını içerir.

## Kaynaktan derleme

Gereksinimler: x86-64 işlemci, CMake 3.20+, C++20 derleyici (MSVC 2022, GCC 11+ veya
Clang 14+). AVX2 yoksa SSE2 ve skaler yollar otomatik kullanılır.

**Windows (Visual Studio 2022, "x64 Native Tools" komut istemi veya PowerShell)**

```powershell
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
.\build\src\Release\vex.exe --version
```

Her push'ta GitHub Actions'taki `windows-mingw-cross` işi de bir `vex.exe` ve
`vex_tests.exe` üretir (artifact).

**Linux / WSL**

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
sudo cmake --install build   # isteğe bağlı: /usr/local/bin/vex
```

**Linux'tan Windows için çapraz derleme (MinGW-w64)**

```sh
cmake -S . -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-win -j      # build-win/src/vex.exe
```

## Kullanım

```powershell
vex [seçenekler] "<sorgu>"
vex explain "<sorgu>"          # plan, alanlar, JIT/DFA ve ön filtreler
vex count <dosya>...           # SIMD satır sayımı
vex cpu                        # algılanan SIMD seviyesi
```

| seçenek | anlamı |
|---|---|
| `-o, --output=table\|csv\|json\|jsonl` | çıktı biçimi (varsayılan `table`) |
| `--format=jsonl\|csv\|tsv\|lines` | girdi biçimini zorla |
| `--engine=row\|vector` | yürütme motoru (varsayılan `vector`; `row` referans motordur) |
| `-j, --threads=N` | iş parçacığı sayısı (0 = tüm çekirdekler) |
| `--isa=scalar\|sse2\|avx2` | SIMD seviyesini zorla |
| `--stats` | taranan bayt, satır, eşleşme ve hız bilgisini stderr'e yaz |

Ortam değişkenleri: `VEX_ISA=sse2` SIMD seviyesini seçer, `VEX_JIT=0` JIT'i kapatır
(DFA yorumlayıcısı kullanılır), `VEX_IO=mmap|read` dosyaları haritalar ya da bloklar
halinde okur (varsayılan Windows'ta `read`, Linux'ta `mmap`).

`--stats` yalnızca sorguyu ölçer; programın açılışı ve kapanışı dahil değildir:

<p align="center">
  <img src="docs/assets/windows-query.png" alt="Windows PowerShell'de 1 GiB JSONL üzerinde --stats ile GROUP BY sorgusu" width="100%">
</p>

### grep gibi kullanım ve hata mesajları

`-o jsonl` eşleşen kayıtları dosya taranırken, bulundukça yazar. Sözdizimi ve anlam hataları `^` ile
tam yerini gösterir:

<p align="center">
  <img src="docs/assets/windows-grep-errors.png" alt="jsonl çıktısı ve konum gösteren hata mesajları" width="100%">
</p>

### İkili telemetri

Sabit uzunluklu kayıtlar küçük bir metin şemasıyla tanımlanır (`sensors.bin.schema`);
aynı SQL ve aynı motorlar kullanılır:

<p align="center">
  <img src="docs/assets/windows-binary.png" alt="ikili telemetri dosyası üzerinde GROUP BY ve CSV çıktısı" width="100%">
</p>

### Diğer örnekler

```powershell
# iç içe alanlar ve NULL kontrolü
vex "SELECT http.path, COUNT(*) FROM 'api.jsonl' WHERE http.status >= 500 AND user IS NOT NULL
     GROUP BY http.path ORDER BY 2 DESC LIMIT 10"

# birçok dosya birden ve yalnızca yoğun servisler
vex "SELECT service, COUNT(*) AS n, COUNT(DISTINCT user_id) FROM 'logs/*.jsonl'
     WHERE level IN ('ERROR', 'FATAL') AND latency_ms BETWEEN 100 AND 5000
     GROUP BY service HAVING n > 1000 ORDER BY n DESC"

# sütun adlarıyla CSV; Excel'in ; ayraçlı dosyaları da olur
vex "SELECT city, SUM(amount) AS total FROM 'sales.csv' GROUP BY city ORDER BY total DESC"

# boru: '-' standart girdidir
curl.exe -s https://example.com/app.jsonl | vex "SELECT level, COUNT(*) FROM '-' GROUP BY level"

# metin fonksiyonları ve sonucun ikinci sayfası
vex "SELECT substr(ts, 1, 13) AS hour, COUNT(*) FROM 'app.jsonl' WHERE lower(service) = 'auth'
     GROUP BY substr(ts, 1, 13) ORDER BY hour LIMIT 24 OFFSET 24"

# düz metin loglar: tek alan `line`
vex "SELECT COUNT(*) FROM 'access.log' WHERE line =~ ' 5[0-9][0-9] '"

# Windows yolları olduğu gibi yazılabilir
vex "SELECT COUNT(*) FROM 'C:\logs\new\app.jsonl' WHERE level = 'WARN'"

# CSV olarak dışarı aktar
vex -o csv "SELECT ts, service, latency_ms FROM 'app.jsonl' WHERE latency_ms > 1000" > slow.csv
```

Sorgu dilinin tamamı (tipler, NULL kuralları, regex sözdizimi, ikili şema biçimi):
[docs/tr/QUERY.md](docs/tr/QUERY.md).

## Girdi biçimleri

| biçim | seçilme | alanlar |
|---|---|---|
| JSONL | `.jsonl`, `.ndjson`, `.json` veya `FORMAT jsonl` | JSON anahtarları, iç içe yollar `a.b.c`, tüm satır `_line` |
| CSV, TSV | `.csv`, `.tsv` veya `FORMAT csv\|tsv` | başlıktaki sütunlar, tüm kayıt `_line` |
| düz metin | diğer uzantılar veya `FORMAT lines` | `line` |
| ikili | `.bin` veya `FORMAT binary [SCHEMA 'yol']` | şemadaki alanlar (varsayılan şema: `<dosya>.schema`) |

## Doğruluk nasıl sağlanıyor

Her hızlı yol, basit bir referansla otomatik olarak karşılaştırılır:

- **Vektör motoru ↔ satır motoru** ve **1/2/3/7 iş parçacığı ↔ tek iş parçacığı:**
  Rastgele binlerce sorgu, kaçışlı, bozuk ve CRLF satırlar içeren rastgele veride
  çalıştırılır; çıktılar bayt bayt aynı olmalıdır.
- **JIT ↔ DFA ↔ NFA ↔ std::regex:** Rastgele desen ve metinlerle karşılaştırılır.
- **AVX2 ↔ skaler çekirdekler:** Rastgele tamponlarda, hizalama ve uzunluk kenar
  durumlarıyla karşılaştırılır.
- **JSON çıkarıcı:** Rastgele bozulmuş satırlarla AddressSanitizer altında denenir.
- **Tam toplam:** Python `math.fsum` ile bit düzeyinde aynıdır.
- **Mutasyon testleri:** Kasıtlı sokulan hataların karşılaştırma testlerinde
  yakalandığı doğrulanmıştır.
- **CI:** GCC ve Clang ile ASan/UBSan, TSan, Windows MSVC ve MinGW derlemesi.

Aynı test paketi gerçek bir Windows 11 makinesinde de çalıştırıldı:

<p align="center">
  <img src="docs/assets/windows-tests.png" alt="vex_tests.exe Windows'ta: 86 test, 0 hata" width="100%">
</p>

## Bilinen sınırlar

- Yalnızca x86-64 için yazıldı. JIT x86-64 kodu üretir; SIMD dosyaları x86 intrinsics kullanır.
- Windows PowerShell 5.1 programlar arasında metni ASCII olarak aktarır; `ç`, `?` olarak
  gelir. Önce `$OutputEncoding = [Text.UTF8Encoding]::new()` çalıştırın. Dosyayı doğrudan
  okumak, boruyla vermekten her zaman daha hızlıdır.
- CSV dosyalarında başlık olmalı. Neredeyse her alan tırnaklıysa kayıt sonlarını tek iş
  parçacığı bulur; bu dosyalar çok çekirdekten daha az yararlanır.
- Dosya okunurken kısaltılırsa (log rotation), vex çökmez ve eksik sonucu tammış gibi yazmaz;
  hata mesajıyla, 1 koduyla durur.
- Metin UTF-8 olmalı (BOM'lu ya da BOM'suz). PowerShell 5.1'de `>` ile yazılanlar gibi
  UTF-16 dosyalar hata mesajıyla reddedilir; dönüştürmek için
  `Get-Content in.jsonl | Set-Content -Encoding UTF8 out.jsonl`.
- İfadelerde parantez, `NOT` ve eksi işareti en fazla 64 seviye iç içe olabilir, ağaç
  derinliği en fazla 256'dır; `AND`/`OR` zincirleri istenen uzunlukta olabilir. Regex
  grupları en fazla 64 seviye iç içe olabilir.
- Regex: geri başvuru (backreference), lookaround ve `\b` yok. `^`/`$` yalnızca desenin
  (veya en üst düzey bir alternatifin) başında/sonunda kullanılabilir. `.` bir UTF-8
  karakterine, `\w \d \s` yalnızca ASCII'ye karşılık gelir.
- `-o csv`, `-o json` ve `-o jsonl`, satırları bulundukça yazar ve bellek kullanımı
  sonuçla birlikte büyümez. Toplama fonksiyonu ya da `ORDER BY` içeren sorgular ve `table`
  çıktısı ise sonucu önce bellekte toplar.
- `GROUP BY` ve `COUNT(DISTINCT x)` her farklı değeri bellekte tutar: grup başına yaklaşık
  0,8 KB. Çok büyük bir dosyada neredeyse her satırda farklı olan bir alana göre gruplamak
  gigabaytlarca bellek ister.
- 2^64 − 1'e kadar olan tamsayılar (örneğin 64 bit kimlikler) karşılaştırmada,
  `GROUP BY`, `ORDER BY`, `MIN`/`MAX`/`SUM` işlemlerinde ve çıktıda basamak kaybetmez.
  Aritmetik (`+ - * /`) ve `AVG` double ile hesaplanır; 2^53'ü aşan sonuçları yuvarlanır.
- `--stats` içindeki bozuk satır sayısı yalnızca okunan satırları kapsar. Ön filtrenin
  hiç okumadığı satırlar sayılmaz.

## Dizin yapısı

```
include/vex/   arayüzler: io, simd, scan, json, query, regex, jit, exec, util
src/           uygulama ve CLI
tests/         bağımlılıksız test altyapısı, birim ve karşılaştırma testleri
tools/         JSONL ve ikili telemetri üreteçleri, sürüm notu betiği
bench/         satır sayımı, regex motorları, sorgu motorları, araç karşılaştırması
docs/          sorgu dili, mimari, ölçümler, yol haritası (İngilizce; Türkçesi docs/tr/), README görselleri
cmake/         MinGW-w64 araç zinciri dosyası
```

## Lisans

vex, [MIT lisansı](LICENSE) ile dağıtılır. Copyright (c) 2026 Mustafa Çağatay Özdem.

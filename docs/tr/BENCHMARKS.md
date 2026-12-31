# Ölçümler

[English](../BENCHMARKS.md)

Ortam: 2 çekirdekli Linux VM (Intel Xeon @ 2.10 GHz, AVX2), GCC 13, `-O3` Release derleme,
sıcak sayfa önbelleği. Veri: `tools/gen_logs.py` ile üretilmiş sentetik uygulama logları.
Her ölçüm, işlem başlatma süresi dahil duvar saati süresidir. Aksi belirtilmedikçe 3
denemenin en iyisidir. Bütün araçların cevapları birbiriyle karşılaştırıldı ve aynı
çıktı.

Yeniden üretmek için:

```sh
python3 tools/gen_logs.py --size 1G --out data/app_1g.jsonl
python3 bench/engines.py data/app_1g.jsonl            # DuckDB ve Polars
python3 bench/compare.py data/app_1g.jsonl --runs 3   # ripgrep, jq ve DuckDB
```

## Windows 11 masaüstü (16 iş parçacığı)

Gerçek bir Windows 11 makinesinde, Windows PowerShell 5.1 içinde, MinGW ile derlenmiş
`vex.exe` ile ölçüldü (README'deki ekran görüntüleri bu çalıştırmadan):

| sorgu (1 GiB JSONL, 7,56 milyon satır) | süre | hız |
|---|---:|---:|
| `level = 'ERROR' AND msg =~ 'ERR_5[0-9]{2}'` + servis bazında COUNT/AVG | **164 ms** | 6,11 GiB/s |

Bu, vex 1.0'da `--stats` ile yazılan süredir. Dosyanın haritası kaldırılmadan önce biter; bu iş
Windows'ta toplam sürenin önemli bir bölümünü alıyordu (aşağıya bakın).

### 5 GB dosya: haritalama ve blok okuma

40,4 milyon satır (5,03 GiB), sıcak önbellek, 10 çekirdek / 16 iş parçacığı, 5 denemenin en
iyisi, programın başından kapanmasına kadar. vex 1.3.1 dosyayı haritalar; 1.4.0
`ReadFile` ile okur:

| sorgu | 1.3.1 | 1.4.0 | |
|---|---:|---:|---:|
| `level = 'ERROR'` + servis başına COUNT/MAX | 1433 ms | **628 ms** | 2,3x |
| `msg =~ 'ERR_50[0-9]'` sayısı | 1393 ms | **668 ms** | 2,1x |
| `ORDER BY latency_ms DESC LIMIT 5` | 1703 ms | **944 ms** | 1,8x |
| `COUNT(DISTINCT user_id)` | 3626 ms | **1223 ms** | 3,0x |
| seviye başına AVG (her satırı okur) | 2026 ms | **1195 ms** | 1,7x |
| ilk sorgu, tek iş parçacığı | 4375 ms | **2798 ms** | 1,6x |

`VEX_IO=mmap` ile 1.4.0, `COUNT(DISTINCT)` dışında 1.3.1 kadar yavaştır.

## Ham JSONL'de DuckDB ve Polars

1 GiB (7,56 milyon satır), 2 çekirdekli Linux VM, 3 denemenin en iyisi, `bench/engines.py` ile
ölçüldü. vex'in süresi programın başından kapanmasına kadardır. DuckDB 2.0.1 ve Polars 2.2.0'a
şema elle verildi, kütüphane yükleme süresi sayılmadı. Cevapların hepsi aynıydı.

| sorgu | vex 1.4.0 | DuckDB | Polars | DuckDB tablosu |
|---|---:|---:|---:|---:|
| servis başına hata | **0,18 s** | 1,34 s | 1,99 s | 0,06 s |
| regex sayısı | **0,17 s** | 1,23 s | 2,08 s | 0,18 s |
| en yavaş 5 istek | **0,53 s** | 1,03 s | 1,80 s | 0,002 s |
| farklı kullanıcı | **0,71 s** | 1,12 s | 1,83 s | 0,05 s |
| seviye ortalaması | **0,73 s** | 1,18 s | 1,83 s | 0,07 s |

Son sütun, dosya önce bir DuckDB tablosuna aktarıldıktan sonraki süredir; aktarma 2,1 saniye
sürdü. Aynı veri defalarca sorgulanacaksa doğru seçim budur. Sorguların tam hali
[İngilizce sayfada](../BENCHMARKS.md#duckdb-and-polars-on-raw-jsonl).

## ripgrep ve DuckDB, 1 GiB JSONL (vex 1.0)

| soru | vex | ripgrep 14.1 | DuckDB 2.0 `read_json_auto` |
|---|---:|---:|---:|
| `level = 'ERROR'` olan satır sayısı | **0,184 s** | 0,254 s | 1,162 s |
| `msg =~ 'ERR_(5[0-9]+\|1337) time'` sayısı | 0,247 s | **0,205 s** | 1,365 s |
| `status >= 500` için servis bazında COUNT + AVG | **0,578 s** | — | 1,424 s |

## 256 MiB JSONL (1,89 milyon satır), jq dahil (vex 1.0)

jq tek deneme ile ölçüldü.

| soru | vex | ripgrep | jq 1.7 | DuckDB |
|---|---:|---:|---:|---:|
| `level = 'ERROR'` sayısı | **0,052 s** | 0,062 s | 4,595 s | 0,356 s |
| `msg =~ ...` sayısı | 0,070 s | **0,055 s** | 9,977 s | 0,406 s |
| servis bazında COUNT + AVG | **0,166 s** | — | — | 0,398 s |

## Motorlar ve bileşenler

`bench/query_bench.cpp` ölçümleri, dosya önceden belleğe alınmış ve süreç içinde
(5 denemenin en iyisi; VM'de ölçümler ±%15 oynayabilir):

| sorgu (256 MiB, 1 iş parçacığı) | satır motoru | vektör motoru |
|---|---:|---:|
| `WHERE level = 'ERROR' AND msg =~ 'ERR_5'` + GROUP BY | 526 ms | **171 ms** |
| `WHERE msg CONTAINS 'timeout'` | 405 ms | **170 ms** |
| `WHERE latency_ms > 4900` (literal yok, ayrıştırma sınırlı) | 244 ms | 242 ms |

| sorgu (1 GiB, vektör motoru) | 1 iş parçacığı | 2 iş parçacığı |
|---|---:|---:|
| `level = 'ERROR'` + GROUP BY servis | 520 ms | 258 ms |

`bench/regex_bench.cpp`, 64 MB logun her satırında `ERR_(5[0-9]+|1337) time(out)?`
deseni:

| motor | GiB/s |
|---|---:|
| ön filtre + JIT (varsayılan) | 3,15 |
| JIT (ön filtresiz) | 1,03 |
| tablo DFA | 0,37 |
| Thompson NFA | 0,06 |

`bench/bench_count.sh`, satır sayımı:

| araç | GiB/s |
|---|---:|
| `wc -l` | 6,45 |
| vex skaler (SWAR, `popcnt`'siz taban) | 1,61 |
| vex SSE2 | 7,94 |
| vex AVX2 | 9,90 |

## Notlar

- ripgrep yalnızca metin arar. vex ise alan anlamını uygular: `level` anahtarının değeri,
  JSON kaçışları, NULL kuralları. Hız farkının küçük kalmasının nedeni match-first
  taramadır (bkz. `ARCHITECTURE.md`).
- Sayısal filtreli GROUP BY sorgusunda zorunlu bir literal yoktur. Bu yüzden her satır
  tembel olarak ayrıştırılır; süre JSON çıkarıcının hızıyla sınırlıdır.
- DuckDB her sorguda JSON'u baştan okur, yani vex ile aynı "zero-ingestion" koşulundadır.
  Veri DuckDB'nin kendi formatına yüklendikten sonra yapılan sorgular bu ölçümün
  kapsamında değildir.

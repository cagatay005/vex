# Mimari

[English](../ARCHITECTURE.md)

```
sorgu metni ──► query::tokenize ──► query::parse ──► AST
                                                    │
                                     exec::make_plan (anlamsal kontrol, alan slotları,
                                     regex derleme, ORDER BY çözümleme)
                                                    │
dosya ──► io::MappedFile (mmap) ──► exec::execute ──┤
                                     │  parçalara böl (split_lines / split_records)
                                     │  her parça bir iş parçacığında:
                                     │    scan_vector (varsayılan) veya scan_rows (referans)
                                     │  kısmi sonuçları girdi sırasıyla birleştir
                                     ▼
                              exec::finalize (aggregate çıktıları, sıralama, LIMIT)
                                     ▼
                              exec::render (table / csv / json / jsonl)
```

## Modüller

| modül | sorumluluk |
|---|---|
| `io` | Dosyayı salt okunur olarak haritalamak: Linux'ta `mmap` + `madvise`, Windows'ta `CreateFileMapping`; dosya desenleri; standart girdi |
| `simd` | Satır sonu sayma/bulma ve alt dizi arama çekirdekleri: skaler (SWAR), SSE2, AVX2; çalışma anında seçim |
| `scan` | Kopyasız satır gezgini (CRLF desteğiyle) |
| `csv` | Kayıtlara bölme, başlık ve alan çıkarma |
| `json` | Tembel alan çıkarıcı, kaçış çözme, hızlı sayı ayrıştırma |
| `query` | Lexer, recursive-descent parser, AST, konum bilgili hatalar |
| `regex` | Parser, Thompson NFA, alt küme yapısıyla DFA, zorunlu literal, JIT |
| `jit` | Küçük x86-64 assembler ve W^X çalıştırılabilir bellek |
| `exec` | Değer modeli, planlayıcı, satır ve vektör motorları, GROUP BY tablosu, aggregate'ler, ikili şema, çıktı |

## SIMD çekirdekleri ve dispatch

AVX2 kodu yalnızca `*_avx2.cpp` dosyalarında, `-mavx2` (MSVC'de `/arch:AVX2`) ile
derlenir. Diğer her şey temel x86-64 (SSE2) için derlenir. `simd::detect_isa()` CPUID ile
AVX2'yi ve işletim sisteminin YMM durumunu kaydettiğini (XGETBV) kontrol eder.

AVX2 dosyalarında `std::` şablonları ve paylaşılan inline fonksiyonlar kullanılmaz.
Bunun nedeni, bu tür fonksiyonların AVX2 ile derlenmiş bir kopyasının linker tarafından
seçilip eski bir işlemcide çalıştırılabilmesidir. Bit işlemleri bu yüzden
`util/platform.hpp`'deki `static inline` yardımcılarla yapılır.

- **Satır sonu sayma:** `cmpeq` sonucu (eşleşmede -1) bir bayt akümülatörden çıkarılır.
  255 turda bir `sad_epu8` ile toplanır, tur başına 64 bayt işlenir.
- **Alt dizi arama:** İğnenin ilk ve son baytı 32 aday konumda aynı anda karşılaştırılır.
  Yalnızca iki karşılaştırmanın da tuttuğu adaylar `memcmp` ile doğrulanır.
- **JSON tarama:** `{`/`[` ve `}`/`]` çiftleri yalnızca 5. bitte farklıdır. Bu bit
  temizlenince her çift tek karşılaştırmaya düşer.

## Tembel JSON çıkarıcı

İstenen alan yolları bir ağaçta (trie) tutulur. Ayrıştırıcı yalnızca nesne anahtarlarını
okur. İstenmeyen bir anahtarın değeri, tırnak/kaçış ve yapı karakterleri için AVX2
taramasıyla atlanır; doğrulanmaz. İstenen tüm alanlar bulununca satırın geri kalanı hiç
okunmaz. Ayrıştırma sırasında karşılaşılan bozukluk satırı "malformed" yapar.

Sayılar Clinger'ın hızlı yoluyla çevrilir: en fazla 19 basamak, 2^53'e sığan bir tamsayı
ve 22'yi aşmayan bir onluk üs varsa tek bir bölme kesin sonucu verir. Diğer durumlar,
JSON sayı dilbilgisi kontrol edildikten sonra `std::from_chars`'a gider. `nan`, `inf` ve
`1e999` sayı kabul edilmez.

## CSV

Tırnaklı alandaki satır sonu kaydı bitirmez; bu yüzden CSV herhangi bir satır sonundan
kesilemez. `csv::split` kayıt sonlarını bir kez dolaşır: tırnaksız metin `memchr` ile
atlanır, yalnızca tırnak içeren kayıtlar ayrıştırılır. Bir kaydın nerede bittiği yalnızca
önceki kaydın sonundan ileriye bakılarak belirlenir; girdi nasıl kesilirse kesilsin aynı
kayıtlar çıkar. Hiç tırnak içermeyen parçalar JSONL ile aynı satır yollarını kullanır.

Bir değer ham metninden yalnızca `""` yerine `"` geldiğinde farklıdır. Tırnak içermeyen bir
ön filtre literali bu yüzden kayıtta aynen geçmek zorundadır.

## Dosya okuma

Linux'ta dosyalar haritalanır. Windows'ta haritalama pahalıdır: 4 KiB'lık her sayfa ilk
kullanımda sayfa hatası verir, büyük bir dosyanın haritasını kaldırmak da sorgu bittikten
sonra tek iş parçacığında uzun sürer. Orada her iş parçacığı dosyayı kendisi açar ve kendi
bayt aralığını, yeniden kullanılan 1 MiB'lık bir tampona okur (`executor.cpp`,
`scan_disk`). Aralık, içinde *başlayan* satırları temsil eder: aralıktan önce başlamış satır
atlanır, son satırın sonuna kadar okunur; dosyayı bölmek için ayrı bir geçiş gerekmez. CSV
dosyaları her zaman haritalanır, çünkü bir kaydın nerede başladığı önceki tırnaklara bağlıdır.

## Standart girdi

`io::StandardInput` ayrı bir iş parçacığında okur. `execute_pipe` o ana kadar geleni alır,
son tam kayıttan sonra keser ve küçük bir dosya gibi çalıştırır; kısmi sonuçlar sırayla
birleştirilir. Veri işlenenden hızlı gelirse bloklar kendiliğinden büyür.

## Satır ön filtresi (match-first tarama)

`exec/line_filter.cpp`, WHERE'in en üst düzey AND koşullarından satırda bulunması zorunlu
literaller çıkarır:

- `alan = 'metin'`: metin bir sayı değilse.
- `alan =~ desen`, `LIKE`, `CONTAINS`: desenin zorunlu literali sayıya benzemiyorsa.
- `_line` / `line` üzerindeki aynı koşullar.

**Neden güvenli?** Bir JSON metin değeri, satırda kaçış kullanılmadıkça aynen geçer.
Her kaçış da ters bölü ile başlar. Bu yüzden alan değerine dayanan bir literal, yalnızca
hiç ters bölü içermeyen satırları eleyebilir.

Sayıya benzeyen literaller atlanır, çünkü `500` satırda `5e2` olarak yazılmış olabilir.
Mantıksal değerler, nesneler ve diziler satırda zaten aynen geçtiği için sorun çıkarmaz.

Vektör motoru bu literali satır satır değil, parçanın tamamında arar. Yalnızca isabetin
(veya bir ters bölünün) olduğu satırı keser ve aradaki satırları hiç bölmez. Satır sayısı
istenirse aradaki bölgeler SIMD ile sayılır.

## Regex → DFA → x86-64

1. **Parser:** Sınıfları "ASCII bayt kümesi + çok baytlı kısım" olarak tutar. Çok baytlı
   kısım şunlardan biridir: hiçbiri, tümü, şu diziler, şunlar hariç tümü. Böylece `.` ve
   `[^ç]` UTF-8 karakter düzeyinde doğru çalışır.
2. **Thompson NFA:** Bayt, ayrım ve iki tür kabul durumu içerir: "hemen" ve "girdi
   sonunda" (`$`). Çapasız seçenekler, her baytta kendine dönen bir "herhangi bayt"
   döngüsünden başlar. Böylece arama anlamı otomata gömülür.
3. **DFA:** Alt küme yapısıyla kurulur. Tüm NFA bayt kümelerinde aynı davranan baytlar
   tek sınıfa toplanır (genellikle 256 yerine 5–20 sınıf). Kabul edilen ve ölü durumlar
   yutucudur. DFA 4096 durumu aşarsa kurulmaz ve NFA kullanılır.
4. **JIT:** Her DFA durumu bir kod bloğudur: bitti mi kontrolü, bayt okuma, ilerleme ve
   bayt aralıkları üzerinde ikili arama ile bir sonraki bloğa atlama. Kabul `return 1`,
   ölü durum `return 0` olur. Yalnızca `r8`, `r9` ve `eax` kullanılır; bunlar SysV ve
   Win64'te çağıranın kaydettiği yazmaçlardır. Bu sayede fonksiyon yığına dokunmayan bir
   yaprak fonksiyondur ve iki çağrı kuralına da yalnızca ilk iki `mov` ile uyarlanır.
   Bellek önce RW olarak ayrılır, kod kopyalanır, sonra RX yapılır.

## Motorlar

- **Satır motoru (`row_engine.cpp`):** Kayıt kayıt çalışan, okunması kolay referans
  motordur.
- **Vektör motoru (`vector_engine.cpp`):** 1024'lük bloklar halinde çalışır. WHERE,
  "true" ve "false" bit maskeleri üretir; NULL, ikisinin de dışında kalandır. Kurallar:
  - `AND`: sağ taraf yalnızca solun FALSE olmadığı satırlarda hesaplanır.
  - `OR`: sağ taraf yalnızca solun TRUE olmadığı satırlarda hesaplanır.
  - `NOT`: iki maskeyi yer değiştirir.
  - `alan op sayı`: blok sütununda AVX2 `cmp_pd` ile hesaplanır.

  Filtreyi geçen satırlar için kalan alanlar okunur. Aggregate'ler sütun sütun
  güncellenir; her aggregate durumu değerlerini yine girdi sırasıyla görür.

## LIMIT'li ORDER BY

Vektör motoru, kısmi sonuçların birleştirilmesi ve aggregate çıktısı yalnızca en iyi `k`
satırı tutar (`exec/top_rows.hpp`). Satırlar girdi sırasıyla toplanır; `2k + 1024` satır
birikince kararlı bir sıralamayla `k` satıra indirilir. İlk indirmeden sonra, o anki
`k`. satırdan iyi olmayan bir satır yalnızca sıralama sütunları hesaplanarak elenir. Satır
motoru hâlâ her şeyi sıralar; böylece testler ikisini karşılaştırabilir.

## Belirlenimcilik

Sonucun motordan ve iş parçacığı sayısından bağımsız olması bir tasarım kuralıdır:

- Kısmi sonuçlar girdi sırasıyla birleştirilir. Grupların ilk görülme sırası ve LIMIT
  satırları bu yüzden korunur.
- SUM/AVG, Shewchuk'un tam toplamıyla (`ExactSum`, Python `math.fsum` ile bit düzeyinde
  aynı) hesaplanır. Toplama sırası sonucu değiştirmez.
- Sıralama kararlıdır.

Testler bu kuralı her derlemede rastgele sorgularla denetler.

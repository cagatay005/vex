# vex sorgu dili

[English](../QUERY.md)

## Dilbilgisi

```
SELECT [DISTINCT] ( * | ifade [AS ad] , ... )
FROM 'dosya' [FORMAT jsonl|csv|tsv|lines|binary] [SCHEMA 'şema-dosyası']
[WHERE koşul]
[GROUP BY ifade , ...]
[HAVING koşul]
[ORDER BY ifade [ASC|DESC] , ...]
[LIMIT n]
[OFFSET n]
```

Anahtar kelimeler büyük/küçük harf duyarsızdır. `--` ile başlayan kısım satır sonuna
kadar yorumdur.
Parantez, `NOT` ve eksi işareti en fazla 64 seviye iç içe olabilir, bir ifadenin derinliği
en fazla 256 seviyedir; daha uzun `AND`/`OR` zincirleri her zaman geçerlidir (dengeli
ağaç olarak kurulur).

## Değerler ve alanlar

| yazım | anlamı |
|---|---|
| `42`, `3.5`, `1e3` | sayı (double; 2^64 − 1'e kadar tamsayılar kesin kalır, aşağıya bakın) |
| `'metin'` veya `"metin"` | metin; `''` veya `\'` tırnak, `\\` ters bölü, `\n` `\t` kontrol karakteri. Diğer `\x` dizileri olduğu gibi kalır, böylece regex kaçışları (`'\d+'`) bozulmaz |
| `TRUE`, `FALSE`, `NULL` | mantıksal değerler ve NULL |
| `level`, `http.status` | alan; noktalar iç içe JSON nesnelerine iner |
| `` `garip anahtar` `` | boşluk veya özel karakter içeren anahtar |
| `_line` | ham satırın tamamı (JSONL ve düz metin) |
| `line` | düz metin biçiminde tek alan |

`FROM` ve `SCHEMA` içindeki yollar olduğu gibi alınır. `'C:\logs\new.jsonl'` içindeki
`\n` satır sonuna dönüşmez. Yalnızca `''` tek tırnağa dönüşür.

`FROM` bir desenle birden çok dosyayı gösterebilir: `*` herhangi sayıda karakterin, `?` tek
bir karakterin yerine geçer ve yolun her yerinde kullanılabilir
(`'logs/2026-*/app-?.jsonl'`). `/` (Windows'ta `\` de) ve baştaki nokta ile eşleşmezler.
Dosyalar yol sırasıyla (bayt sırası; `app-10`, `app-2`'den önce gelir) tek bir dosyaymış
gibi okunur. Hiçbir dosyayla eşleşmeyen desen hatadır; adı gerçekten desenle aynı olan bir
dosya varsa o kullanılır. İkili dosya desenlerinde `SCHEMA` açıkça yazılmalıdır.

`FROM '-'` standart girdiyi okur. `FORMAT` aksini söylemedikçe JSONL kabul edilir; ikili
veri için `SCHEMA` gerekir.

Sayılar double olarak tutulur; double 2^53'e kadar her tamsayıyı tam gösterir. Bunun
ötesindeki, mutlak değeri 2^64 − 1'e kadar olan tamsayılar (64 bit kimlikler, nanosaniye
zaman damgaları, ikili `u64`/`i64` alanları) kesin değerlerini de korur: karşılaştırma,
`GROUP BY`, `ORDER BY`, `MIN`, `MAX`, `SUM` ve tüm çıktı biçimleri bu değeri kullanır;
yani `9007199254740993` ile `9007199254740992` farklı değerlerdir. Aritmetik ve `AVG`
double ile hesaplanır.

JSON değerlerinin dönüşümü: sayı → sayı, metin → metin (kaçışlar çözülür, `\u00e7`
dahil), `true/false` → mantıksal, `null` ve olmayan alan → NULL, nesne ve dizi → ham
JSON metni.

Metin dosyaları UTF-8 olarak okunur. Dosyanın başındaki UTF-8 bayt sırası işareti (BOM)
atlanır. UTF-16 işaretiyle başlayan dosyalar (PowerShell 5.1'de `>` böyle yazar) boş sonuç
vermek yerine hata mesajıyla reddedilir.

## Operatörler (öncelik sırası, düşükten yükseğe)

| operatör | açıklama |
|---|---|
| `OR` | |
| `AND` | |
| `NOT` | |
| `= != <> < <= > >=` | karşılaştırma (`==` da kabul edilir) |
| `=~` `!~` | regex eşleşir / eşleşmez (desenin herhangi bir yerde geçmesi yeterli) |
| `CONTAINS`, `NOT CONTAINS` | alt dizi içerir |
| `LIKE`, `NOT LIKE` | SQL LIKE: `%` herhangi bir dizi, `_` tek karakter, tüm metin eşleşmeli |
| `x IN (a, b, ...)`, `NOT IN` | `x = a OR x = b OR ...` ile aynı; uzun sabit listeleri hızlıdır |
| `x BETWEEN a AND b`, `NOT BETWEEN` | `x >= a AND x <= b` ile aynı (iki uç da dahil) |
| `IS NULL`, `IS NOT NULL` | |
| `+ -` | toplama, çıkarma |
| `* /` | çarpma, bölme (sıfıra bölme NULL verir) |
| `-x` | eksi |

`=~`, `!~` ve `LIKE` operatörlerinin sağ tarafı metin sabiti olmalıdır; bu sayede desen
sorgu başında bir kez derlenir.

### NULL ve tür kuralları

- vex SQL'deki üç değerli mantığı kullanır: NULL içeren bir karşılaştırma NULL verir.
  `WHERE` yalnızca TRUE olan satırları geçirir. `NOT NULL` NULL'dur. `FALSE AND NULL`
  FALSE'tur. `TRUE OR NULL` TRUE'dur.
- İki taraf da sayıya çevrilebiliyorsa sayısal karşılaştırma yapılır. Tamamı JSON sayısı
  olan metinler de sayı sayılır: `"500" = 500` doğrudur.
  Baştaki sıfırlar kabul edilir; `"08" >= 8` ve `"007" = 7` de doğrudur. Bir kodu metin
  olarak karşılaştırmak için tırnak kullanın: `code = '007'`, `"7"` ile eşleşmez.
- İki metin bayt sırasıyla karşılaştırılır (`'10' < '9'`).
- Karşılaştırılamayan türlerde (ör. sayıya çevrilemeyen bir metinle bir sayı, ya da
  mantıksal bir değerle bir sayı) `=` FALSE, `!=` TRUE verir. Sıralama operatörleri ise
  NULL verir.
- `x NOT IN (1, NULL)`, SQL'deki gibi hiçbir zaman TRUE olmaz: NULL ile karşılaştırma
  bilinmeyendir.
- Regex, LIKE ve CONTAINS sayı ve mantıksal değerleri metin biçimleri üzerinden test
  eder (`status =~ '^5'`).

## Fonksiyonlar

| fonksiyon | sonuç |
|---|---|
| `lower(x)`, `upper(x)` | `x`'in küçük / büyük harfli hali |
| `length(x)` | karakter sayısı |
| `substr(x, başlangıç)`, `substr(x, başlangıç, uzunluk)` | `x`'in bir bölümü; ilk karakter 1'dir, eksi başlangıç sondan sayar (`-1` son karakter). `substring` de aynıdır |

UTF-8 karakterleriyle çalışırlar. Sayılar ve mantıksal değerler metin biçimleriyle
kullanılır, NULL verilirse NULL döner. Harf fonksiyonları Latin, temel Yunan ve Kiril
harflerini dil kuralı uygulamadan çevirir: `lower('I')` `i`, `lower('İ')` `i`, `upper('ı')`
`I`, `upper('i')` de `I` verir (Türkçe kuralı değil). `length` adlı bir alan çalışmaya devam
eder; yalnızca `length(` fonksiyondur.

`WHERE lower(level) = 'error'` her satırı ayrıştırmak zorundadır. `level =~ '(?i)^error$'`
aynı satırları verir ve daha hızlıdır.

## Aggregate'ler

| fonksiyon | sonuç |
|---|---|
| `COUNT(*)` | satır sayısı |
| `COUNT(x)` | `x`'in NULL olmadığı satır sayısı |
| `COUNT(DISTINCT x)` | `x`'in NULL dışındaki farklı değerlerinin sayısı |
| `SUM(x)`, `AVG(x)` | sayıya çevrilebilen değerler üzerinden tam yuvarlanmış toplam / ortalama; değer yoksa NULL |
| `MIN(x)`, `MAX(x)` | sayısal değer varsa sayısal sıra, yoksa metinlerin bayt sırası |

- Aggregate içeren bir sorguda, aggregate dışında kalan her alan `GROUP BY`'da aynen
  geçmelidir. `SELECT a + 1 ... GROUP BY a + 1` geçerlidir.
- `GROUP BY` olmayan bir aggregate sorgusu, boş girdide bile tek satır döndürür
  (`COUNT(*) = 0`).
- `HAVING`, grupları toplama bittikten sonra süzer. Aggregate'leri (seçilmiş olsun
  olmasın), `GROUP BY` ifadelerini ve `SELECT`'teki takma adları kullanabilir:
  `SELECT service, COUNT(*) AS n ... GROUP BY service HAVING n > 100`.
- `SELECT DISTINCT` tekrar eden sonuç satırlarını atar, her birinin ilkini tutar. Bu
  durumda `ORDER BY` yalnızca seçilen sütunları kullanabilir.
- `GROUP BY` ve `DISTINCT`, `500` sayısı ile `"500"` metnini ayrı tutar; `=` ise eşit
  sayar. `1` ile `1.0` aynı değerdir.
- `ORDER BY` kullanılmazsa gruplar ilk görüldükleri sırayla gelir.

## ORDER BY ve LIMIT

`ORDER BY` şunlardan birini alabilir:

- bir takma ad (`ORDER BY n DESC`),
- bir sütun numarası (`ORDER BY 2`),
- SELECT'teki bir ifadeyle aynı ifade,
- başka herhangi bir ifade (gizli sütun olarak hesaplanır).

Sıralama kararlıdır. NULL'lar her iki yönde de sona gider. Türler arası sıra: false <
true < sayılar < metinler. `LIMIT` varsa bellekte yalnızca en iyi satırlar tutulur. `ORDER BY` yoksa `LIMIT`'e ulaşıldığında tarama durur.

`OFFSET n` sonucun ilk `n` satırını atlar; `LIMIT 10 OFFSET 20` 21-30. satırları verir.
Atlanan satırların yine de bulunması gerekir.

## Düzenli ifadeler

| sözdizimi | anlamı |
|---|---|
| `abc`, `\.`, `\\`, `\t`, `\n`, `\xHH` | sabitler |
| `.` | herhangi bir UTF-8 karakteri |
| `[abc]`, `[a-z]`, `[^0-9]`, `[çğış]` | karakter sınıfı; aralıklar ASCII olmalı |
| `\d \w \s`, `\D \W \S` | ASCII rakam / kelime / boşluk ve tümleyenleri |
| `( )`, `(?: )` | gruplama |
| `a\|b` | seçenek |
| `* + ? {n} {n,} {n,m}` | tekrar; sonda `?` (tembel) kabul edilir, sonucu değiştirmez |
| `^`, `$` | desenin veya en üst düzey bir seçeneğin başı / sonu |
| `(?i)` | desenin başında: ASCII büyük/küçük harf duyarsız |

Desteklenmeyenler (açık hata mesajı verilir): geri başvurular, lookaround, `\b`,
grubun içinde `^`/`$`. Gruplar en fazla 64 seviye iç içe olabilir.

Motor seçimi otomatiktir. Önce desenin zorunlu literali SIMD ile aranır. Sonra DFA'nın
x86-64 JIT kodu çalışır; JIT yoksa tablo DFA'sı, DFA çok büyükse (4096 durumdan fazla)
NFA simülasyonu kullanılır. `vex explain` hangi yolun seçildiğini gösterir.

## CSV

`.csv` ve `.tsv` dosyaları (ya da `FORMAT csv` / `FORMAT tsv`) RFC 4180'e göre okunur:

- İlk kayıt başlıktır. Adlar olduğu gibi kullanılır, gerekirse ters tırnakla
  (`` `birim fiyat` ``); `user.name` o adlı sütundur. Adsız sütun `column<N>` olur,
  tekrarlanan adlar `x`, `x_2`, ... olur. Başlıksız dosyalar desteklenmez.
- Ayraç, başlıkta en çok geçendir: `,` `;` sekme `|`. `FORMAT tsv` her zaman sekme
  kullanır.
- Tırnaklı alan ayraç, satır sonu ve tırnak yerine `""` içerebilir; en fazla 1 MiB olabilir.
- Boş alan NULL'dır, `""` ise boş metin.
- JSON sayısı olan alan, tırnaklı olsun olmasın sayıdır; `1.50` bu yüzden `1.5` okunur.
  Kodlar metin kalır ve basamakları korunur: `007`, `12e4` ve 2^64 ile üstündeki tamsayılar. `true` ve `false` da
  metindir: `'true'` ile karşılaştırın. `12,5` gibi virgüllü ondalıklar da metindir.
- `ORDER BY`, `08` gibi sıfırla başlayan değerleri sayıların arasına yerleştirir.
- Başlıktan fazla ya da az alanı olan veya kapanan tırnaktan sonra metin içeren kayıtlar
  bozuk sayılır: atlanır ve sayılır. Boş satırlar yok sayılır.
- Birden çok dosyada sütunlar adlarıyla eşleştirilir; bir dosyada olmayan sütun orada
  NULL'dır. Hiçbir dosyada olmayan sütun hatadır.
- `SELECT *` bütün sütunları, `_line` ham kaydı verir.

## İkili şema dosyası

```
# yorum
record 24        # isteğe bağlı: kayıt boyutu (varsayılan: alanların toplamı)
ts        u64
sensor    u16
temp      f32
humidity  f32
status    u8
battery   u8
skip      4      # dolgu baytları
```

Türler: `u8 i8 u16 i16 u32 i32 u64 i64 f32 f64` (little-endian). Bütün alanlar sayı
olarak okunur, NaN NULL sayılır. Dosya sonundaki yarım kayıt atlanır ve bozuk kayıt
olarak sayılır. `SELECT *` şemadaki tüm alanları verir.

## Çıktı biçimleri

- `table`: insanlar için. Sayılar en fazla 6 ondalıkla yazılır, çok uzun hücreler
  kısaltılır, sütunlar UTF-8 genişliğine göre hizalanır.
- `csv`: RFC 4180 tırnaklama, tam hassasiyet; NULL boş hücre olur.
- `json` (dizi) ve `jsonl` (satır başına bir nesne): tam hassasiyet; NULL `null` olur.

Toplama fonksiyonu ve `ORDER BY` yoksa `csv`, `json` ve `jsonl` satırları dosya
taranırken, girdi sırasıyla yazılır. Çıktı yazılamazsa (örneğin disk doluysa) vex durur ve
1 koduyla çıkar.

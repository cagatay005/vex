# Yol haritası

[English](../ROADMAP.md)

Her aşama küçük ve test edilmiş commit'lerle ilerledi. Her aşamanın sonunda çalışan bir
`vex` komutu vardı.

## Aşama 0: İskelet
- [x] CMake projesi, derleyici uyarıları, sanitizer seçeneği
- [x] Bağımlılıksız küçük test altyapısı + CTest
- [x] GitHub Actions: GCC/Clang, ASan/UBSan, TSan, Windows MSVC, MinGW

## Aşama 1: Sıfır kopya G/Ç ve SIMD satır tarama
- [x] `MappedFile`: `mmap` + `madvise` ile RAII dosya haritalama
- [x] Satır sonu sayma çekirdekleri: skaler (SWAR), SSE2, AVX2
- [x] Çalışma anında CPU özelliği algılama ve çekirdek seçimi
- [x] `find_newline` + `LineReader` (CRLF desteğiyle)
- [x] `vex count <dosya>`
- [x] JSONL log üreteci ve `wc -l` karşılaştırması

## Aşama 2: Sorgu dili
- [x] Lexer: anahtar kelimeler, tanımlayıcılar, sabitler, `=~` `!~`
- [x] Parser: `SELECT ... FROM ... WHERE ... GROUP BY ... ORDER BY ... LIMIT`
- [x] AST ve `^` ile hatalı yeri gösteren mesajlar
- [x] `vex explain`

## Aşama 3: Tembel JSONL ayrıştırma
- [x] AVX2 ile tırnak/kaçış ve yapı karakteri tarama
- [x] Yalnızca istenen (iç içe olabilen) anahtarları çıkaran, bulunca duran çıkarıcı
- [x] Clinger hızlı yolu + `from_chars` ile sayı ayrıştırma, JSON dilbilgisi kontrolü
- [x] Bozuk satırlarda hata yerine atlama + sayaç; rastgele bozma testi

## Aşama 4: Yürütme motoru v1
- [x] Üç değerli mantık, sayısal dönüşüm kuralları
- [x] `COUNT`, `SUM`, `AVG`, `MIN`, `MAX`
- [x] Açık adresli `GROUP BY` hash tablosu
- [x] `ORDER BY` (takma ad / sütun numarası / ifade) + `LIMIT`
- [x] table / csv / json / jsonl çıktı

## Aşama 5: Regex (referans motor)
- [x] UTF-8 farkında parser, `(?i)`, çapalar
- [x] Thompson NFA ve küme simülasyonu
- [x] Bayt sınıflarıyla DFA, durum sınırı
- [x] Zorunlu literal ön filtresi + AVX2 alt dizi arama
- [x] `std::regex` ile rastgele karşılaştırma testi

## Aşama 6: JIT regex
- [x] Küçük x86-64 assembler (`objdump` ile doğrulanmış kodlamalar)
- [x] DFA → makine kodu
- [x] W^X çalıştırılabilir bellek (`mmap`/`mprotect`, `VirtualAlloc`/`VirtualProtect`)
- [x] NFA'ya karşı rastgele test

## Aşama 7: Vektörleştirilmiş yürütme
- [x] 1024'lük bloklar, bit maskeli üç değerli filtreler
- [x] Sayısal filtrelerde AVX2 karşılaştırma
- [x] İki aşamalı tembel çıkarma, sütun sütun aggregate
- [x] Satır ön filtresi ve match-first tarama
- [x] Satır motoruna karşı rastgele sorgu testi (mutasyon testiyle sınanmış)

## Aşama 8: Paralellik
- [x] Satır/kayıt sınırında parçalama, iş kuyruğu
- [x] Girdi sırasıyla birleştirme, tam yuvarlanmış toplam
- [x] İş parçacığı sayısından bağımsızlık testi, ThreadSanitizer

## Aşama 9: İkili telemetri
- [x] Metin şema biçimi, 10 sayısal tür, dolgu
- [x] Aynı motorlarla ikili kaynak sorgulama
- [x] İkili telemetri üreteci

## Aşama 10: Platform ve ölçüm
- [x] Windows yerel desteği (dosya haritalama, JIT belleği, UTF-8 komut satırı)
- [x] MinGW araç zinciri ve Windows CI
- [x] ripgrep / jq / DuckDB ile karşılaştırmalı ölçüm (`docs/BENCHMARKS.md`)

## Aşama 11: Günlük sorgular (1.2)
- [x] `ORDER BY` + `LIMIT`: bellek kullanımı yalnızca limite bağlı
- [x] `IN`, `BETWEEN`, `HAVING`, `DISTINCT`, `COUNT(DISTINCT x)`
- [x] Tek sorguda birden çok dosya (`'logs/*.jsonl'`)

## Aşama 12: Yeni girdiler (1.3)
- [x] Bloklar halinde okunan standart girdi ve borular
- [x] CSV ve TSV

## Aşama 13: Windows'ta hız (1.4)
- [x] Haritalama yerine `ReadFile` ile blok okuma
- [x] `COUNT(DISTINCT x)` için bitişik tablolar
- [x] `lower()`, `upper()`, `length()`, `substr()`, `OFFSET`

## Sonrası için fikirler
- Milyonlarca gruplu `GROUP BY` için daha az bellek
- Tırnaksız CSV dosyalarında blok okuma
- Çok literalli ön filtre için Teddy benzeri SIMD çoklu arama
- AArch64 (NEON) çekirdekleri ve JIT

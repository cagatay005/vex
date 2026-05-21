# Yol haritası

Her aşama küçük, test edilmiş commit'lerle ilerler. Bir aşama bitmeden sonrakine geçilmez;
her aşamanın sonunda çalışan bir `vex` komutu vardır.

## Aşama 0 — İskelet
- [x] CMake projesi, derleyici uyarıları, sanitizer seçeneği
- [x] Bağımlılıksız küçük test altyapısı + CTest
- [x] GitHub Actions ile derleme ve test

## Aşama 1 — Sıfır kopya G/Ç ve SIMD satır tarama
- [x] `MappedFile`: `mmap` + `madvise` ile RAII dosya haritalama
- [x] Satır sonu sayma çekirdekleri: scalar, SSE2, AVX2
- [x] Çalışma anında CPU özelliği algılama ve çekirdek seçimi (dispatch)
- [x] `find_newline` + `LineIterator` (CRLF desteğiyle)
- [x] `vex count <dosya>` komutu
- [x] JSONL log üreteci ve ilk benchmark (`wc -l` ile karşılaştırma)

## Aşama 2 — Sorgu dili
- [ ] Lexer: anahtar kelimeler, tanımlayıcılar, sayı/metin sabitleri, `=~` operatörü
- [ ] Parser: `SELECT ... FROM ... WHERE ... GROUP BY ... ORDER BY ... LIMIT`
- [ ] AST ve konum bilgili hata mesajları (`^` ile hatalı yeri gösterme)
- [ ] `vex explain "<sorgu>"`: ayrıştırılan planı yazdırma

## Aşama 3 — Tembel JSONL ayrıştırma
- [ ] SIMD ile tırnak / kaçış (escape) maskesi (simdjson stage-1 fikri)
- [ ] Yalnızca istenen anahtarları çıkaran alan çıkarıcı
- [ ] Hızlı tamsayı / ondalık sayı ayrıştırma
- [ ] Bozuk satırlarda hata yerine atlama + sayaç

## Aşama 4 — Yürütme motoru v1 (satır satır)
- [ ] WHERE ifadelerini değerlendirme: karşılaştırma, `AND`/`OR`/`NOT`, `CONTAINS`
- [ ] `COUNT`, `SUM`, `AVG`, `MIN`, `MAX`
- [ ] `GROUP BY` için açık adresli hash tablosu
- [ ] `ORDER BY` + `LIMIT`, tablo biçiminde çıktı

## Aşama 5 — Regex (referans motor)
- [ ] Regex parser → Thompson NFA
- [ ] NFA yorumlayıcı (doğruluk referansı)
- [ ] Alt küme yapısıyla DFA, durum sayısı sınırı
- [ ] Literal ön filtre: desenden sabit parça çıkarıp SIMD ile arama

## Aşama 6 — JIT regex
- [ ] Küçük x86-64 kod üreteci (emitter)
- [ ] DFA → makine kodu
- [ ] W^X çalıştırılabilir bellek (`mmap` + `mprotect`)
- [ ] Yorumlayıcıya karşı diferansiyel test ve fuzz

## Aşama 7 — Vektörleştirilmiş yürütme
- [ ] 4096 satırlık bloklar, seçim vektörleri
- [ ] Sütunlu alan tamponları, SIMD karşılaştırma filtreleri
- [ ] Blok bazlı aggregate güncelleme

## Aşama 8 — Paralellik
- [ ] Dosyayı satır sınırında parçalara bölme
- [ ] İş parçacığı başına yerel aggregate, sonunda birleştirme

## Aşama 9 — İkili telemetri
- [ ] Şema tanımı, sabit uzunluklu kayıtlar
- [ ] Aynı sorgu motorunu ikili kaynakla çalıştırma

## Aşama 10 — Platform ve ölçüm
- [ ] Windows yerel desteği (`CreateFileMapping`, `VirtualAlloc`)
- [ ] ripgrep / DuckDB / jq ile karşılaştırmalı benchmark raporu

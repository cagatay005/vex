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

## Derleme

Gereksinimler: Linux x86-64 (Windows'ta WSL2), GCC 11+ veya Clang 14+, CMake 3.20+.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

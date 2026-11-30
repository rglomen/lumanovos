# ARK — LumanovOS Sistem Yöneticisi Yapay Zeka Ajanı

ARK, çekirdeğin yanında çalışan ve sistemi gözetleyip yöneten bir ajan olacak.

## Tasarım fikri

```
 ┌──────────────┐   olaylar/metrikler   ┌──────────────┐
 │   KERNEL     │ ───────────────────▶  │     ARK      │
 │ (zamanlayıcı,│                       │ (kullanıcı   │
 │  bellek,     │ ◀───────────────────  │  modu servis)│
 │  sürücüler)  │   politika/komutlar   └──────┬───────┘
 └──────────────┘                              │
                                     yerel küçük model / kurallar
                                     ya da ağ üzerinden büyük model (HTTPS)
```

- ARK, çekirdeğin **içinde** çalışmayacak. Ayrıcalıklı bir kullanıcı modu servisi olacak. Böylece bir hatası çekirdeği çökertmez.
- Çekirdek ARK'a bir kanal (IPC mesaj kapıları) üzerinden şunları gönderir: SMP CPU yükü, bellek baskısı, çöken süreçler, sürücü ve ağ olayları.
- ARK sınırlı ve denetlenebilir **komutlarla** karşılık verir: süreç sonlandırma, önbellek boşaltma, güç/ağ politikası, kullanıcıya masaüstü bildirimi (`notify`) gösterme.
- Her ARK kararı loglanır. Tehlikeli işlemler için kullanıcı onayı gerekir.

## Ön koşullar (tamamlandı)

- [x] Sanal bellek + kullanıcı modu (ring 3) + sistem çağrıları
- [x] Çok çekirdekli SMP süreçler ve zamanlayıcı (scheduler)
- [x] IPC (mesaj kapıları + paylaşılan bellek)
- [x] Dosya sistemi (LumFS: model, günlük ve kural dosyaları için)
- [x] Ağ + TLS 1.3 / X.509 yığını (uzak model API çağrıları için)

İlk ARK sürümü kural tabanlı olacak ("bellek %90 üstü → en büyük önbelleği boşalt"). Daha sonra küçük bir yerel model ve HTTPS üzerinden uzak model bağlantısı eklenecek.

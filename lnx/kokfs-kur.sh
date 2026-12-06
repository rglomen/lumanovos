#!/bin/sh
# LumanovOS kok dosya sistemi kurulumu - QEMU'daki derleme sanal makinesinde (busybox) calisir.
#   $1 = calisma dizini (/r): girdi/ (paketler, ayarlar), kok/ (kurulan sistem)
# debootstrap'in yaptigini yapar: temel paketleri acar, dpkg ile hepsini kurar, ayarlar, squashfs yazar.
set -e
R=$1
G=$R/girdi
K=$R/kok
adim() { echo "KOKFS: $*"; }

adim "temel paketler aciliyor"
rm -rf $K
mkdir -p $K/usr/bin $K/usr/sbin $K/usr/lib $K/usr/lib64 $K/etc/dpkg/dpkg.cfg.d
ln -s usr/bin $K/bin; ln -s usr/sbin $K/sbin; ln -s usr/lib $K/lib; ln -s usr/lib64 $K/lib64
cp $G/dpkg-lumanov.cfg $K/etc/dpkg/dpkg.cfg.d/01-lumanov
mkdir -p /tmp/ac
for d in $(cat $G/temel.txt); do
    ( cd /tmp/ac && ar x $G/deb/$d data.tar.xz && xzcat data.tar.xz | tar -x -C $K && rm -f data.tar.xz )
done
# debootstrap gibi: paket betiklerinin ihtiyac duydugu, normalde postinst'in kurdugu baglantilar
[ -e $K/usr/bin/sh ] || ln -s dash $K/usr/bin/sh
[ -e $K/usr/bin/awk ] || ln -s mawk $K/usr/bin/awk
mkdir -p $K/var/lib/dpkg/info $K/var/lib/dpkg/updates $K/paket $K/proc $K/sys $K/dev $K/tmp $K/run
: > $K/var/lib/dpkg/status
: > $K/var/lib/dpkg/available
chmod 1777 $K/tmp
mount --bind $G/deb $K/paket
mount -t proc proc $K/proc
mount --bind /sys $K/sys
mount --bind /dev $K/dev
printf '#!/bin/sh\nexit 101\n' > $K/usr/sbin/policy-rc.d     # kurulum sirasinda hizmet baslatma
chmod 755 $K/usr/sbin/policy-rc.d

export DEBIAN_FRONTEND=noninteractive DEBCONF_NONINTERACTIVE_SEEN=true LC_ALL=C LANG=C
export PATH=/usr/sbin:/usr/bin:/sbin:/bin HOME=/root
# busybox komut adlarini once kendi icinde arar (chroot dpkg -> busybox dpkg!): hep tam yol
ck() { chroot $K /usr/bin/env "$@"; }
yol() { for a in "$@"; do grep "^$a " $G/liste.txt | cut -d' ' -f2 | sed 's|^|/paket/|'; done; }

adim "dpkg: temel sistem"
kur() { yes '' | ck dpkg --force-depends --install "$@"; }
kur $(yol base-passwd)
kur $(yol base-files)
kur $(yol dpkg)
[ -e $K/etc/localtime ] || ln -sf /usr/share/zoneinfo/UTC $K/etc/localtime
kur $(yol libc6 libc-bin)
kur $(yol perl-base)
rm -f $K/usr/bin/awk; kur $(yol mawk)
kur $(yol debconf)
yes '' | ck dpkg --force-depends --install $(sed 's|^|/paket/|' $G/temel.txt)
ck sh -c 'echo "code code/add-microsoft-repo boolean false" | debconf-set-selections'

adim "dpkg: tum paketler ($(wc -l < $G/liste.txt))"
ck dpkg --force-depends --force-confold --skip-same-version --install $(cut -d' ' -f2 $G/liste.txt | sed 's|^|/paket/|')
ck dpkg --configure -a
ck dpkg --audit && adim "dpkg: tutarli"

adim "LumanovOS ayarlari"
cp -a $G/katman/. $K/
cp $G/ayar.sh $K/tmp/ayar.sh
ck /bin/bash /tmp/ayar.sh
rm -f $K/tmp/ayar.sh $K/usr/sbin/policy-rc.d

umount $K/paket $K/proc $K/sys $K/dev
rmdir $K/paket
adim "boyut: $(du -sm $K | cut -f1) MB"

adim "squashfs yaziliyor"
mount --bind /dev $K/dev
ck mksquashfs / /dev/vdb -noappend -comp zstd -Xcompression-level 15 -b 1M -no-progress -quiet \
    -wildcards -e 'proc/*' 'sys/*' 'dev/*' 'run/*' 'tmp/*'
umount $K/dev
adim "tamam"

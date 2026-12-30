#!/bin/bash
# Installs the databases' machine onto a blank disk. make_disk.py runs it as root in a machine of
# QEMU that is thrown away afterwards; it is not for a computer that somebody uses.
#
#   in_builder.sh TARGET FILES SNAPSHOT
#
# TARGET is the disk, FILES the folder with key.pub and this folder's other files, SNAPSHOT the
# moment of Ubuntu's archive, whose signature apt checks as always.
set -euo pipefail
target=$1 files=$2 snapshot=$3
[[ -b $target && -z $(blkid -p -o value -s PTTYPE "$target") ]] || { echo "$target is not a blank disk"; exit 1; }
export DEBIAN_FRONTEND=noninteractive LC_ALL=C.UTF-8

key=/usr/share/keyrings/ubuntu-archive-keyring.gpg
for pocket in noble noble-updates noble-security; do
  echo "deb [signed-by=$key] https://snapshot.ubuntu.com/ubuntu/$snapshot $pocket main universe"
done > /tmp/sources.list
rm -rf /etc/apt/sources.list.d/* && cp /tmp/sources.list /etc/apt/sources.list
apt-get -q update
apt-get -q -y install --no-install-recommends mmdebstrap gdisk dosfstools systemd-ukify systemd-boot-efi

# The firmware starts one file: the kernel, its first files and its words in one.
sgdisk --new 1:0:+96M --typecode 1:ef00 --new 2:0:0 --typecode 2:8300 "$target"
udevadm settle
mkfs.vfat -F 32 -n START "${target}1"
mkfs.ext4 -q -L machine -m 0 -J size=8 -O ^resize_inode "${target}2"
mkdir -p /new  # on this machine's own disk: the installation needs more room than its result

mmdebstrap --mode=root --variant=essential --components=main,universe \
  --dpkgopt='path-exclude=/usr/share/doc/*' --dpkgopt='path-exclude=/usr/share/man/*' \
  --dpkgopt='path-exclude=/usr/share/info/*' --dpkgopt='path-exclude=/usr/share/locale/*' \
  --essential-hook='mkdir -p "$1/etc/postgresql-common" "$1/etc/initramfs-tools" &&
    echo "create_main_cluster = false" > "$1/etc/postgresql-common/createcluster.conf"' \
  --include=linux-image-virtual,initramfs-tools,zstd,systemd-sysv,udev,kmod,iproute2,nftables \
  --include=openssh-server,python3,postgresql-16,memcached,tcpdump,e2fsprogs \
  noble /new /tmp/sources.list

# What Hyper-V and QEMU give a machine; nothing looks for more.
printf '%s\n' hv_vmbus hv_storvsc hv_netvsc hv_utils virtio_pci virtio_blk virtio_net ext4 \
  > /new/etc/initramfs-tools/modules
sed -i 's/^MODULES=.*/MODULES=list/' /new/etc/initramfs-tools/initramfs.conf
version=$(basename /new/lib/modules/*)
for module in hv_storvsc hv_netvsc sch_netem; do
  chroot /new modinfo -k "$version" -F filename "$module" || { echo "no $module in $version"; exit 1; }
done
chroot /new update-initramfs -c -k "$version" 2>&1 | tail -3
mount "${target}1" /mnt && mkdir -p /mnt/EFI/BOOT
ukify build --linux="/new/boot/vmlinuz-$version" --initrd="/new/boot/initrd.img-$version" \
  --cmdline='root=LABEL=machine rw console=tty0 console=ttyS0,115200 quiet loglevel=4' \
  --output=/mnt/EFI/BOOT/BOOTX64.EFI
lsinitramfs() { chroot /new lsinitramfs "/boot/initrd.img-$version"; }
lsinitramfs | grep -E 'hv_(vmbus|storvsc|netvsc)\.ko' || { echo 'the first files lack a driver'; exit 1; }
rm -rf /new/boot/*

# Who gets in: this key alone. '*' is a password that nothing matches.
chroot /new useradd --create-home --shell /bin/bash --password '*' bench
for home in root home/bench; do
  install -d -m 700 "/new/$home/.ssh"
  install -m 600 "$files/key.pub" "/new/$home/.ssh/authorized_keys"
done
chroot /new chown -R bench:bench /home/bench
chroot /new usermod --password '*' root
if awk -F: '$2 != "*" && $2 !~ /^!/ { print; bad = 1 } END { exit !bad }' /new/etc/shadow; then
  echo 'somebody has a password'; exit 1
fi
rm -f /new/etc/ssh/ssh_host_*  # made at each start
install -m 644 "$files/sshd.conf" /new/etc/ssh/sshd_config.d/00-machine.conf
install -m 755 "$files/machine.py" /new/usr/local/sbin/machine
install -m 644 "$files/machine.service" "$files/way-in.service" /new/etc/systemd/system/
install -m 644 "$files/machine.network" /new/etc/systemd/network/machine.network
echo databases > /new/etc/hostname
echo 'LABEL=machine / ext4 rw,noatime 0 1' > /new/etc/fstab
: > /new/etc/machine-id

# No work of its own while something is measured, and no service of the packages.
chroot /new systemctl mask -q postgresql.service memcached.service getty.target \
  getty@.service serial-getty@.service getty-static.service systemd-logind.service systemd-networkd-wait-online.service ssh.socket ssh.service cron.service \
  nftables.service systemd-timesyncd.service systemd-tmpfiles-clean.timer
for timer in /new/usr/lib/systemd/system/*.timer; do
  chroot /new systemctl mask -q "$(basename "$timer")"
done
chroot /new systemctl enable -q systemd-networkd.service machine.service

rm -rf /new/var/lib/apt/lists/* /new/var/cache/* /new/tmp/* /new/usr/share/perl/*/unicore/lib/*/*.pl.bak
chroot /new dpkg-query -W -f '${Package} ${Version}\n' > /new/usr/share/machine-packages
echo "== packages"
grep -E '^(postgresql-16|memcached|linux-image-virtual|openssh-server) ' /new/usr/share/machine-packages
echo "== room, in MiB"
du -xm --max-depth=4 /new | sort -rn | head -40
mkdir -p /onto && mount "${target}2" /onto
cp -a /new/. /onto/
df -m /onto /mnt | sed 's/^/== /'
umount /mnt /onto
sync
echo '== the disk is made'

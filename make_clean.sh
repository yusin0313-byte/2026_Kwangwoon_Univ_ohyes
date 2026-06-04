sudo pkill -9 fuse_caafs
sudo umount -l /tmp/fuse_mount
make clean
cd ./detector/ && make clean
cd ..
cd ./external_module/ && make clean
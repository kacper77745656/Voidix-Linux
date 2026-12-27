# The 32-bit graphics drivers in $DEST for the makers in $GPU (vstore: those of this computer's cards; `build` with an older vstore: not
# set, Intel). Runs in the folder with the Vulkan drivers. The OpenGL drivers of all makers are one library (libgallium), and what
# programs load by the driver's name is one small file, too.
cd "$DEST/lib32/dri"
[ -e libdril_dri.so ] || mv iris_dri.so libdril_dri.so
rm -f iris_dri.so radeonsi_dri.so nouveau_dri.so ../libvulkan_intel.so ../libvulkan_radeon.so ../libvulkan_nouveau.so
cd "$OLDPWD"
rm -rf "$DEST/etc/vulkan"; mkdir -p "$DEST/etc/vulkan/icd.d"
for maker in ${GPU-intel}; do
	case $maker in intel) vk=intel gl=iris ;; amd) vk=radeon gl=radeonsi ;; nvidia) vk=nouveau gl=nouveau ;; *) continue ;; esac
	cp -L "libvulkan_$vk.so" "$DEST/lib32/"
	ln -s libdril_dri.so "$DEST/lib32/dri/${gl}_dri.so"
	echo '{ "file_format_version": "1.0.1", "ICD": { "library_path": "/usr/lib32/libvulkan_'$vk'.so", "library_arch": "32", "api_version": "1.4.0" } }' > "$DEST/etc/vulkan/icd.d/${vk}_icd.i686.json"
done

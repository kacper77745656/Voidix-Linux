/* Minimal ELF reader: which shared libraries a program needs (DT_NEEDED)
 * and which name a library provides (DT_SONAME). 64-bit little-endian only. */
#include "vx.h"

#include <elf.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

int is_elf(const char *path)
{
	unsigned char m[4];
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return 0;
	int r = read(fd, m, 4) == 4 && !memcmp(m, ELFMAG, SELFMAG);
	close(fd);
	return r;
}

/* Translate a virtual address to a file offset using the PT_LOAD segments. */
static int vaddr_to_off(const Elf64_Phdr *ph, int n, uint64_t va, uint64_t *off)
{
	for (int i = 0; i < n; i++)
		if (ph[i].p_type == PT_LOAD && va >= ph[i].p_vaddr && va < ph[i].p_vaddr + ph[i].p_filesz) {
			*off = va - ph[i].p_vaddr + ph[i].p_offset;
			return 0;
		}
	return -1;
}

int elf_deps(const char *path, struct strlist *needed, char **soname)
{
	if (soname) *soname = NULL;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	struct stat st;
	if (fstat(fd, &st) || st.st_size < (off_t)sizeof(Elf64_Ehdr)) { close(fd); return 0; }
	size_t sz = st.st_size;
	unsigned char *m = mmap(NULL, sz, PROT_READ, MAP_PRIVATE, fd, 0);
	close(fd);
	if (m == MAP_FAILED) return -1;
	int ret = 0;
	const Elf64_Ehdr *eh = (const void *)m;
	if (memcmp(eh->e_ident, ELFMAG, SELFMAG) || eh->e_ident[EI_CLASS] != ELFCLASS64 ||
	    eh->e_ident[EI_DATA] != ELFDATA2LSB || (eh->e_type != ET_EXEC && eh->e_type != ET_DYN))
		goto out;
	if (eh->e_phoff == 0 || eh->e_phentsize != sizeof(Elf64_Phdr) ||
	    eh->e_phoff + (uint64_t)eh->e_phnum * sizeof(Elf64_Phdr) > sz)
		goto out;
	const Elf64_Phdr *ph = (const void *)(m + eh->e_phoff);
	const Elf64_Phdr *dyn = NULL;
	for (int i = 0; i < eh->e_phnum; i++)
		if (ph[i].p_type == PT_DYNAMIC) dyn = &ph[i];
	if (!dyn || dyn->p_offset + dyn->p_filesz > sz) goto out;
	const Elf64_Dyn *d = (const void *)(m + dyn->p_offset);
	size_t nd = dyn->p_filesz / sizeof *d;
	uint64_t strtab_va = 0, strsz = 0, stroff;
	for (size_t i = 0; i < nd && d[i].d_tag != DT_NULL; i++) {
		if (d[i].d_tag == DT_STRTAB) strtab_va = d[i].d_un.d_ptr;
		if (d[i].d_tag == DT_STRSZ) strsz = d[i].d_un.d_val;
	}
	if (!strtab_va || vaddr_to_off(ph, eh->e_phnum, strtab_va, &stroff) || stroff + strsz > sz) goto out;
	const char *strtab = (const char *)m + stroff;
	ret = 1;
	for (size_t i = 0; i < nd && d[i].d_tag != DT_NULL; i++) {
		if (d[i].d_tag != DT_NEEDED && d[i].d_tag != DT_SONAME) continue;
		uint64_t o = d[i].d_un.d_val;
		if (o >= strsz || !memchr(strtab + o, 0, strsz - o)) continue;
		if (d[i].d_tag == DT_NEEDED && needed && !sl_has(needed, strtab + o)) sl_add(needed, strtab + o);
		if (d[i].d_tag == DT_SONAME && soname && !*soname) *soname = xstrdup(strtab + o);
	}
out:
	munmap(m, sz);
	return ret;
}

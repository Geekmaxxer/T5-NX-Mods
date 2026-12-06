#include <stddef.h>

/* Mesa's nv_cubin reader is only used by the optional Vulkan CUDA binary
 * import extension. Reject binary import without parsing any ELF data.
 * See Mesa's src/nouveau/meson.build and src/nouveau/vulkan/nvk_cubin.c. */
typedef struct Elf Elf;
typedef struct Elf_Scn Elf_Scn;
typedef struct Elf_Data Elf_Data;
typedef struct Elf64_Ehdr Elf64_Ehdr;
typedef struct Elf64_Shdr Elf64_Shdr;

unsigned elf_version(unsigned version) { return version <= 1 ? 1 : 0; }
Elf *elf_memory(char *image, size_t size) { (void)image; (void)size; return NULL; }
int elf_kind(Elf *elf) { (void)elf; return 0; }
int elf_end(Elf *elf) { (void)elf; return 0; }
int elf_errno(void) { return 1; }
const char *elf_errmsg(int error) { (void)error; return "NVK CUDA binary import is unavailable on this build"; }
int elf_getshdrstrndx(Elf *elf, size_t *index) { (void)elf; (void)index; return -1; }
Elf_Scn *elf_getscn(Elf *elf, size_t index) { (void)elf; (void)index; return NULL; }
Elf_Scn *elf_nextscn(Elf *elf, Elf_Scn *section) { (void)elf; (void)section; return NULL; }
Elf_Data *elf_getdata(Elf_Scn *section, Elf_Data *data) { (void)section; (void)data; return NULL; }
char *elf_strptr(Elf *elf, size_t section, size_t offset) { (void)elf; (void)section; (void)offset; return NULL; }
Elf64_Ehdr *elf64_getehdr(Elf *elf) { (void)elf; return NULL; }
Elf64_Shdr *elf64_getshdr(Elf_Scn *section) { (void)section; return NULL; }

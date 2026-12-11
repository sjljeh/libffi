/* Probe for HAVE_AS_X86_64_UNWIND_SECTION_TYPE: the assembler and the linker must both accept an .eh_frame section
   of type @unwind. Mirrors the conftest1.s/conftest2.c pair in configure.ac. */

__asm__(".text\n"
        ".globl foo\n"
        "foo:\n"
        "jmp bar\n"
        ".section .eh_frame,\"a\",@unwind\n"
        "bar:\n"
        ".text\n");

extern void foo(void);

int main(void)
{
    foo();
    return 0;
}

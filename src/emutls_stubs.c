/*
 * emutls_stubs.c – Emulated-TLS storage stubs for LLVM < 17 Windows builds.
 *
 * When building without LTO, LLVM's -femulated-tls turns every __thread
 * variable into an __emutls_v.<name> metadata object whose storage must
 * exist somewhere.  On Linux the linker merges these from libc via LTO;
 * on Windows with LLVM 13 we provide weak-zero stubs so the link succeeds.
 *
 * _ThreadRuneLocale – FreeBSD per-thread ctype locale pointer.
 * Initialised to NULL → ctype falls back to _DefaultRuneLocale (C locale).
 */

struct __emutls_object {
    unsigned long size;   /* sizeof the TLS variable  */
    unsigned long align;  /* alignof the TLS variable */
    union { unsigned long index; void *address; } u;
    void *value;          /* initial value (NULL = zero-init per thread) */
};

/* _ThreadRuneLocale is const RuneLocale * (pointer = 8 bytes, 8-byte aligned) */
__attribute__((weak))
struct __emutls_object __emutls_v__ThreadRuneLocale
    __asm__("__emutls_v._ThreadRuneLocale")
    = { 8, 8, {0}, 0 };

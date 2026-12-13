/* The zero word that ends .eh_frame, linked last (crtend.o's job in a hosted link).
   libgcc's __register_frame_info walks .eh_frame until a zero length; an image linked
   -nostartfiles has no terminator, and the walk runs off into the next section. */
  .section .eh_frame,"a",%progbits
  .balign 4
  .4byte 0

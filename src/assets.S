/* Binary assets embedded into the executable (Wii and PC builds): the two fonts, the three licence texts the Licenses screen shows
   (M4 Increment 4d) and the cursor images (M5 H7a: "Wii Homebrew Cursors" by drmr, public domain, unmodified; see assets/cursors/README.txt). The texts are the very files the release
   package ships, so there is one copy of each in the repository. */
	.section .rodata
	.balign 4

	.global asset_font_medium
asset_font_medium:
	.incbin "assets/fonts/RoundedMplus-Medium.ttf"
	.global asset_font_medium_end
asset_font_medium_end:

	.balign 4
	.global asset_font_bold
asset_font_bold:
	.incbin "assets/fonts/RoundedMplus-Bold.ttf"
	.global asset_font_bold_end
asset_font_bold_end:

	.balign 4
	.global asset_license_gpl
asset_license_gpl:
	.incbin "LICENSE"
	.global asset_license_gpl_end
asset_license_gpl_end:

	.balign 4
	.global asset_license_ofl
asset_license_ofl:
	.incbin "assets/fonts/OFL.txt"
	.global asset_license_ofl_end
asset_license_ofl_end:

	.balign 4
	.global asset_license_notices
asset_license_notices:
	.incbin "THIRD_PARTY_NOTICES.txt"
	.global asset_license_notices_end
asset_license_notices_end:

	.balign 4
	.global asset_cursor_point
asset_cursor_point:
	.incbin "assets/cursors/generic_point.png"
	.global asset_cursor_point_end
asset_cursor_point_end:

	.balign 4
	.global asset_cursor_point_shadow
asset_cursor_point_shadow:
	.incbin "assets/cursors/shadow_point.png"
	.global asset_cursor_point_shadow_end
asset_cursor_point_shadow_end:

	.balign 4
	.global asset_cursor_b
asset_cursor_b:
	.incbin "assets/cursors/generic_b-button.png"
	.global asset_cursor_b_end
asset_cursor_b_end:

	.balign 4
	.global asset_cursor_b_shadow
asset_cursor_b_shadow:
	.incbin "assets/cursors/shadow_b-button.png"
	.global asset_cursor_b_shadow_end
asset_cursor_b_shadow_end:

#if defined(__linux__) && defined(__ELF__)
	.section .note.GNU-stack,"",%progbits
#endif

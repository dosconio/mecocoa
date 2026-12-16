
// ---- NOMMU SERIES ----

#ifdef  _MCU_STM32H7x
#define _MCCA_LITE // another addition for debug but _DEBUG
#undef  CONFIG_ENABLE_MMU
#define CONFIG_ENABLE_MMU 0
#undef  _GUI_DOUBLE_BUFFER
#define _GUI_DOUBLE_BUFFER 0
// FILESYS
#undef  CONFIG_FILESYS_ISO9660
#define CONFIG_FILESYS_ISO9660 0
#undef  CONFIG_FILESYS_UDF
#define CONFIG_FILESYS_UDF 0
#endif

// ---- MMU SERIES ----

#ifdef _MPU_STM32MP13
#undef CONFIG_ENABLE_USB
#define CONFIG_ENABLE_USB 0
#endif

#if (_MCCA & 0xFF00) == 0x1000
#undef _GUI_ENABLE
#define _GUI_ENABLE 0
#undef ENABLE_AUDIOSYS
#define ENABLE_AUDIOSYS 0
#undef CONFIG_ENABLE_USB
#define CONFIG_ENABLE_USB 0
#undef CONFIG_ENABLE_NETWORK
#define CONFIG_ENABLE_NETWORK 0
#undef CONFIG_ENABLE_AUDIOSYS
#define CONFIG_ENABLE_AUDIOSYS 0
#endif


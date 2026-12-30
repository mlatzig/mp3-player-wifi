// #######################################################################
// ###                                                                 ###
// ###                        Core (Utility)                           ###
// ###                                                                 ###
// #######################################################################
#ifndef CORE_H
#define CORE_H 1

#include <stdio.h>

/************************************************************************/
/* Definitions                                                          */
/************************************************************************/
#define CORE_STR_BUF_SIZE		24			// Size of String Buffer

/************************************************************************/
/* SRAM                                                                 */
/************************************************************************/
extern char g_core_str_buf[CORE_STR_BUF_SIZE];

/************************************************************************/
/* Public                                                               */
/************************************************************************/

/** 
 * Inits Module.
 */
void core_init();

/** 
 * Returns Length of String (terminated with \0).
 * 
 * @param str (I) The string buffer. 
 * @return The length.
 */
uint8_t core_strlen(char* str);

/** 
 * Gets formatted string.
 * 
 * @param buffer (I) The Resulting Buffer for String.
 * @param format (I) The format string.
 * @param varg (I) The additional variable arguments. 
 */
void core_sprintf(char *buffer, const char *format, ...);

/**
 * Handles formatted string by function.
 *
 * @param putc (I) Function for handling char output.
 * @param format (I) The format string.
 * @param arp (I) The additional variable arguments.
 */
void core_vfprintf(void (*putc)(char), const char* str, va_list arp);

/**
 * Converts long to string.
 *
 * @param buffer (I) The Resulting Buffer for String.
 * @param val (I) The value.
 * @param radix (I) The radix.
 * @param len (I) The length.
 */
void core_itoa(char *buffer, long val, int radix, int len);

/**
 * Converts long to string.
 *
 * @param putc (I) Function for handling char output.
 * @param val (I) The value.
 * @param radix (I) The radix.
 * @param len (I) The length.
 */
void core_vfitoa(void (*putc)(char), long val, int radix, int len);

/** 
 * Converts String (2 Digits) to Byte.
 * 
 * @param str (I) The string buffer. 
 * @param invalid (I) The value on invalid chars.
 * @return Returns byte, or invalid byte on invalid char.
 */
uint8_t core_dec2_to_byte(char* str, uint8_t invalid);

/** 
 * Converts String to 32Bit.
 * 
 * @param str (I) The pointer to char in string buffer. 
 * @param num (I) The number of digits.
 * @param dec (O) The resulting long.
 * @return If valid char, otherwise false.
 */
bool core_str2long(char* str, uint8_t num, uint32_t* dec);

#endif // CORE_H

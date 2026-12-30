// #######################################################################
// ###                                                                 ###
// ###                        Core (Utility)                           ###
// ###                                                                 ###
// #######################################################################
#include "core.h"

#include "pindef.h"

#include <stdio.h>
#include <stdlib.h>
#include <avr/io.h>
#include <avr/pgmspace.h>
#include <util/delay.h>
#include <ctype.h>

/************************************************************************/
/* Definitions                                                          */
/************************************************************************/
#define CORE_TEMP_DIGITS    16              // Number of Digits

/************************************************************************/
/* SRAM                                                                 */
/************************************************************************/
char g_core_str_buf[CORE_STR_BUF_SIZE];		// string buffer
char g_core_tmp_digits[CORE_TEMP_DIGITS];   // temporary buffer for digits (see 
char *g_core_sprint_buffer;                 // temporary pointer to a string buffer

/************************************************************************/
/* Prototypes                                                           */
/************************************************************************/

/** 
 * Converts Char to current 32Bit.
 * 
 * @param str (I) The pointer to char in string buffer. 
 * @param num (I) The current number.
 * @param dec (O) The resulting long.
 * @return If valid char, otherwise false.
 */
static bool _core_digit2bin(char* str, uint32_t num, uint32_t* dec);

/** 
 * The put() function for sprintf().
 * 
 * @param c (I) The char to add to string buffer. 
 */
static void _core_putc_strg(char c);    

/************************************************************************/
/* Data                                                                 */
/************************************************************************/
const uint32_t CORE_EXP[] PROGMEM = { 1L,10L,100L,1000L,10000L,100000L,1000000L,10000000L,100000000L,1000000000L };

/************************************************************************/
/* Public                                                               */
/************************************************************************/

// Inits Module.
void core_init() {
    // nothing to initialize here (the UART belongs to the stream module)
}

// Returns Length of String (terminated with \0).
uint8_t core_strlen(char* str) {
    int len=0;
    while (*str) {
        str++;
        len++;
    }
    return len;
}

// Gets formatted string.
void core_sprintf(char *buffer, const char *format, ...) {
    g_core_sprint_buffer=buffer;
    va_list arg;
    va_start(arg, format);
    core_vfprintf((&_core_putc_strg), format, arg);
    va_end(arg);
    (*g_core_sprint_buffer)=0; // append 0-term
}

// Handles formatted string by function.
void core_vfprintf(void (*putc)(char), const char* str,  va_list arp) {
    uint8_t d; //d=char
    int8_t r,w,s,l; // r=radix, w=width, s=zeros, l=long
    char *c; // for the while loop only

    while ((d=pgm_read_byte(str++)) != 0) {
        if (d!='%') {
            (*putc)(d);
            continue;
        }
        d=pgm_read_byte(str++);
        w=r=s=l=0;
        if (d=='%') {
            (*putc)(d);
            d=pgm_read_byte(str++);
        }
        if (d=='0') {
            d=pgm_read_byte(str++); 
            s=1;  //padd with zeros
        }
        while ((d>='0')&&(d<='9')) {
            w+=w*10+(d-'0');
            d=pgm_read_byte(str++);
        }
        if (s) {
            w=-w; // padd with zeros if negative
        }            
        if (d=='s') {
            c=va_arg(arp, char*);
            while (*c) {
                (*putc)(*(c++));
            }
            continue;
        }
        if (d=='p') {
            c=va_arg(arp, char*);
            if (c) {
                while (pgm_read_byte(c)) {
                    (*putc)(pgm_read_byte(c++));
                }
            }               
            continue;
        }
        if (d=='c') {
            (*putc)((char)va_arg(arp, int));
            continue;
        }
        if (d=='u') {     // %ul
            r=10;
            d=pgm_read_byte(str++);
        }
        if (d=='l') {     // long =32bit
            l=1;
            if (r==0) {
                r=-10;
            }               
            d=pgm_read_byte(str++);
        }
        if (d=='\0') {
            break;    //avoid crashing if format string is buggy
        }           
        if (d=='u') {
            r=10; // %lu,%llu
        } else if (d=='d'||d=='i') {
            if (r==0) {
                r=-10; //can be 16 or 32bit int
            } 
        } else if (d=='X'||d=='x') {
            r=16; // 'x' added by mthomas
        } else if (d=='b') {
            r=2;
        } else {
            str--; // normal character
        }           
        if (r==0) {
            continue;  // cancel on invalid radix
        }           
        if (l==0) {
            if (r > 0) {                    // unsigned 16bit
                core_vfitoa((putc),(unsigned long)va_arg(arp, uint16_t),r,w); //needed for 16bit int, no harm to 32bit int
            } else {                        // signed 16bit
                core_vfitoa((putc),(long)va_arg(arp, int16_t),r,w);
            }               
        } else if (l==1) {              // singned long 32bit
            core_vfitoa((putc),(long)va_arg(arp, int32_t),r,w); //no matter if signed or unsigned
        }
    }       
}

// Converts long to string.
void core_itoa(char *buffer, long val, int8_t radix, int8_t len) {
    g_core_sprint_buffer=buffer;
    core_vfitoa((&_core_putc_strg),val,radix,len);
    (*g_core_sprint_buffer)=0; // append 0-term
}

// Converts long to string.
void core_vfitoa(void (*putc)(char), long val, int radix, int len) {
    char c, sgn=0, pad=' ';
    int8_t i=0;

    if (radix<0) {
        radix=-radix;
        if (val<0) {
            val=-val;
            sgn='-';
        }
    }
    if (len<0) {
        len=-len;
        pad='0';
    }
    if (len>CORE_TEMP_DIGITS) {
        return;
    }
    do {
        c=(char)((unsigned long)val % radix); //cast!
        if (c>=10) {
            c+=('A'-10);                   //ABCDEF
            } else {
            c+='0';                         //0123456789
        }
        g_core_tmp_digits[i++]=c;
        val=(unsigned long)val/radix;     //cast!
    } while (val);

    if ((sgn!=0)&&(pad!='0')) {
        g_core_tmp_digits[i++]=sgn;
    }
    while (i<len) {
        g_core_tmp_digits[i++]=pad;
    }
    if ((sgn!=0)&&(pad=='0')) {
        g_core_tmp_digits[i++]=sgn;
    }
    do {
		(*putc)(g_core_tmp_digits[--i]);
    } while (i);
}

// Converts String (2 Digits) to Byte.
uint8_t core_dec2_to_byte(char* str, uint8_t invalid) {
    uint32_t w=0;
    if (!core_str2long(str,2,&w)) {
        return invalid;
    }
    return w;
}

// Converts String to 32Bit.
bool core_str2long(char* str, uint8_t num, uint32_t* dec) {
    (*dec)=0;
    for (uint8_t i=0;i<num;i++) {
        if (!_core_digit2bin(str++,pgm_read_dword(&CORE_EXP[num-i-1]),dec)) {
            return false;
        }
    }
    return true;
}

/************************************************************************/
/* Private                                                              */
/************************************************************************/

// Converts Char to current 16Bit-Word.
static bool _core_digit2bin(char* str, uint32_t num, uint32_t* dec) {
    char c=(*str);
    if (!isdigit(c)) {
        return false;
    }
    for (uint8_t i=0;i<(c-'0');i++) {
        (*dec)+=num;
    }
    return true;
}

// The put() function for sprintf().
static void _core_putc_strg(char c) {
    *g_core_sprint_buffer=(char)c;	    // just add the character to buffer
    g_core_sprint_buffer++;
}


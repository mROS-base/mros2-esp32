#ifndef _CMSIS_TYPES_H_
#define _CMSIS_TYPES_H_

#include <stdint.h>
#include <assert.h>
typedef unsigned short uint16_t;
typedef unsigned int bool_t;
#define Inline static inline
/* true and false are keywords in C++; defining them as macros breaks the
 * C++ standard headers included after this one. */
#ifndef __cplusplus
#define false 0U
#define true (!false)
#endif


#endif /* _CMSIS_TYPES_H_ */

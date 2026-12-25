#pragma once
#include <stdint.h>
typedef struct { uint32_t atrans[8]; } qmi_hw_t;
extern qmi_hw_t qmi_hw_sim;
#define qmi_hw (&qmi_hw_sim)
#define QMI_ATRANS1_SIZE_LSB 16

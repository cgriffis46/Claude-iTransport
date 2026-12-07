/*
 * aws.h — the AWS build's step after joining (BRINGUP_AWS): AWS IoT Core
 * over MQTT on mutual TLS. See aws.cpp.
 */
#ifndef BRINGUP_AWS_H
#define BRINGUP_AWS_H

#include "xNetInterface.h"

bool aws_start(xNetInterface &net);   // false: said why on the log
void aws_stats();                     // a [stats] line
int  aws_rssi();                      // the module's last RSSI (bringup.cpp)

#endif /* BRINGUP_AWS_H */

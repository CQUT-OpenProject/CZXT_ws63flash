#pragma once
#include <stdint.h>
int sign_main(int argc, char **argv);
int fwpkg_main(int argc, char **argv);
int inspect_main(int argc, char **argv, int extract);
int list_ports(int json);
void json_string(const char *s);

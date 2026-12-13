# Turn one binary file into a C++ source file holding its bytes.
# Called as: cmake -DINPUT=<file> -DOUTPUT=<file.cpp> -DNAME=<symbol> -P embed_file.cmake
file(READ "${INPUT}" hex HEX)
# 32 bytes per line, then each pair of hex digits becomes 0xNN,
string(REGEX REPLACE "(................................................................)" "\\1\n" hex "${hex}")
string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
file(WRITE "${OUTPUT}"
  "// Generated from ${INPUT}: do not edit\n"
  "extern const unsigned char ${NAME}[] = {\n${bytes}\n};\n"
  "extern const unsigned int ${NAME}_size = sizeof(${NAME});\n")

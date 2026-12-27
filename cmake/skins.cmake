# Puts the text of every skin in DIR into a C++ file: cmake -DDIR=skins -DOUT=Skins.cpp -P cmake/skins.cmake
file(GLOB skins "${DIR}/*.txt")
list(SORT skins)
set(code "namespace kwomo { extern const char* const kSkins[]; const char* const kSkins[] = {\n")
foreach(skin IN LISTS skins)
    file(READ "${skin}" text)
    string(APPEND code "R\"skin(${text})skin\",\n")
endforeach()
file(WRITE "${OUT}" "${code}nullptr}; }\n")

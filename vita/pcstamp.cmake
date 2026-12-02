# Writes OUT = SHA-256 over every res/pc file the VPK ships (name + content).
# vitaplatform.cpp compares it with the copy in ux0:data/rechan/pc and
# re-installs pc/ when they differ. Why not a compile-time __DATE__/__TIME__:
# that only changed when vitaplatform.cpp itself was recompiled, so new text
# files (Vita Buttons menu) stayed uninstalled and the menu showed raw tokens.
file(STRINGS "${LIST}" files)
set(acc "")
foreach(f ${files})
  file(SHA256 "${ROOT}/res/pc/${f}" h)
  string(APPEND acc "${f}=${h}\n")
endforeach()
string(SHA256 total "${acc}")
file(WRITE "${OUT}" "${total}")

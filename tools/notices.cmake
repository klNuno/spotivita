# Bundle notices with the binary, including those from pinned dependencies.
set(notices "${CMAKE_CURRENT_BINARY_DIR}/licenses.txt")
file(WRITE "${notices}" "")
foreach(document notices/components.txt LICENSE notices/Pairing-MIT.txt notices/QrCode-MIT.txt
                 notices/Jakarta-OFL.txt notices/Selawik-OFL.txt notices/FontAwesome.txt common_data/Roboto-LICENSE.txt
                 notices/ImGui-MIT.txt notices/vita2d.txt notices/FreeType.txt
                 notices/Ogg.txt notices/Bzip2.txt notices/Zstd.txt
                 cspot/cspot/bell/cJSON/LICENSE cspot/cspot/bell/nanopb/LICENSE.txt
                 cspot/cspot/bell/tremor/COPYING "${curl_SOURCE_DIR}/COPYING")
  get_filename_component(path "${document}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
  file(READ "${path}" text)
  file(APPEND "${notices}" "${text}\n\n")
endforeach()

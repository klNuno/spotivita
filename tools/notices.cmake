# Bundle notices with the binary, including those from pinned dependencies.
set(notices "${CMAKE_CURRENT_BINARY_DIR}/licenses.txt")
file(WRITE "${notices}" "")
foreach(document notices/components.txt LICENSE notices/Pairing-MIT.txt notices/QrCode-MIT.txt
                 notices/Jakarta-OFL.txt notices/Selawik-OFL.txt notices/FontAwesome.txt common_data/Roboto-LICENSE.txt
                 notices/ImGui-MIT.txt notices/ImGuiVita2d-MIT.txt notices/vita2d.txt
                 notices/FreeType.txt notices/FreeType-bdf-pcf.txt
                 notices/Bzip2.txt notices/Librespot-MIT.txt notices/PthreadEmbedded.txt notices/LGPL-2.1.txt
                 notices/VitaHeaders-MIT.txt notices/TaiHEN-MIT.txt notices/Newlib.txt
                 third_party/cJSON/LICENSE third_party/nanopb/LICENSE.txt
                 third_party/tremor/COPYING "${curl_SOURCE_DIR}/COPYING" notices/CurlInet-ISC.txt)
  get_filename_component(path "${document}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
  file(READ "${path}" text)
  file(APPEND "${notices}" "${text}\n\n")
endforeach()

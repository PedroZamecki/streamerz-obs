# Only release builders use the network. A developer may supply both archives
# in the build directory. Always verify before unpacking or running CMake.
cmake_minimum_required(VERSION 3.20)
function(unpack name url sha)
  set(archive "${CMAKE_CURRENT_BINARY_DIR}/${name}.zip")
  file(DOWNLOAD "${url}" "${archive}" EXPECTED_HASH SHA256=${sha}
    TIMEOUT 180 INACTIVITY_TIMEOUT 30 TLS_VERIFY ON)
  file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${CMAKE_CURRENT_BINARY_DIR}/${name}")
endfunction()
unpack(model
  "https://storage.googleapis.com/mediapipe-models/face_landmarker/face_landmarker/float16/1/face_landmarker.task"
  64184e229b263107bc2b804c6625db1341ff2bb731874b0bcc2fe6544e0bc9ff)
# Tells people from what is behind them.
file(DOWNLOAD
  "https://storage.googleapis.com/mediapipe-models/image_segmenter/selfie_segmenter_landscape/float16/1/selfie_segmenter_landscape.tflite"
  "${CMAKE_CURRENT_BINARY_DIR}/model/selfie_segmenter_landscape.tflite"
  EXPECTED_HASH SHA256=490e9ea734313e0de10fa0cd9e3c6133e36ea4db2b7a49bde9ef019f72796b8e
  TIMEOUT 60 INACTIVITY_TIMEOUT 30 TLS_VERIFY ON)
unpack(ncnn
  "https://github.com/Tencent/ncnn/releases/download/20261020/ncnn-20261020-full-source.zip"
  699d9acc67489eee0993a551ca1ebc247bbf0f4e33babe1dec810e6a9a52b988)

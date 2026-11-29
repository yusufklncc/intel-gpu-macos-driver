# Cases matching one of these extended regexes get SLOW_S (default 300 s) without qpa progress before they count as a
# hang, instead of HANG_S (60 s). Video: big frames (AV1 encode generates a missing 4K/8K input clip inside the case,
# 15 frames, up to 1.5 GB) and the 4K/1080p decode clips. Edit freely.
^dEQP-VK\.video\.encode\.av1\.(1920x1080|3840x2160|7680x4320)_
^dEQP-VK\.video\.decode\.(h264|h265)\.i_p_b_13
^dEQP-VK\.video\.decode\.h264\.(h265_)?interleaved
^dEQP-VK\.video\.decode\.vp9\.tile_
^dEQP-VK\.video\.decode\.av1\.(allintrabc|superres)_8

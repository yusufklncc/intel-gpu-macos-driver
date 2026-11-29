# Cases matching one of these extended regexes get SLOW_S (default 300 s) without qpa progress before they count as a
# hang, instead of HANG_S (60 s). Families known to run long on every driver; edit freely.
^dEQP-VK\.api\.object_management\.max_concurrent\.
^dEQP-VK\.memory\.allocation\.random\.
^dEQP-VK\.memory\.mapping\..*\.full\.
^dEQP-VK\.memory\.pageable_allocation\.
^dEQP-VK\.memory\.pipeline_barrier\.
^dEQP-VK\.ssbo\.layout\.random\.
^dEQP-VK\.synchronization2?\.timeline_semaphore\.(wait|device_host)\.
^dEQP-VK\.api\.buffer\.basic\.size_max
^dEQP-VK\.sparse_resources\.
^dEQP-VK\.memory_model\.
^dEQP-VK\.compute\..*large
^dEQP-VK\.spirv_assembly\.constant_data\.

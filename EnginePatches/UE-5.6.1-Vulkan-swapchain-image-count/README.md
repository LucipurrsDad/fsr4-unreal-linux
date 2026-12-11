# UE 5.6.1: assertion when the Vulkan swapchain comes back with a different image count

`FVulkanViewport::CreateSwapchain` keeps one "rendering done" semaphore per swapchain image across recreations and
asserts that the image count never changes:

    Assertion failed: bCreateSemaphores || RenderingDoneSemaphores.Num() == Images.Num()
    CreateSwapchain, image count is not expected to change  [VulkanViewport.cpp:795]

On Wayland a swapchain recreated with another present mode can have a different number of images (IMMEDIATE/MAILBOX
against FIFO), so switching VSync while the game runs (`UGameUserSettings::SetVSyncEnabled` + apply, or `r.VSync`)
aborts the game. Seen in ASSMAN and in a second 5.6.1 project on KWin 6.8 / RADV.

The patch releases the old semaphores and creates one per image again when the count differs.
Rebuild the VulkanRHI module (see `../UE-5.6.1-Vulkan-secondary-state/README.md` for the installed-build steps).

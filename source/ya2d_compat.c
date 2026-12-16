#include <ya2d/ya2d_main.h>
#include <stdint.h>
#include "boot_trace.h"

enum {
    FENIX_DYNAMIC_TEXTURE_BYTES = 4 * 1024 * 1024,
    FENIX_TEXTURE_BYTES = YA2D_RSX_STATIC_MEMORY_SIZE + FENIX_DYNAMIC_TEXTURE_BYTES
};

_Static_assert(FENIX_TEXTURE_BYTES <= YA2D_RSX_TEXTURE_MEMORY,
               "Fenix texture partitions must fit the SDK texture pool");

/* Variables */
    //ya2d
        static u8  ya2d_inited = 0;
		u32* ya2d_textureMem = NULL;
		u32* ya2d_texturePointer = NULL;
	//User usable
/* Functions */


    int ya2d_init()
    {
        if(ya2d_inited) return 1;
        
		boot_mark("02 pad init");
		if (ioPadInit(7) != 0) return 0;
		boot_mark("03 tiny3d init");
	//Tiny 3D
			if (tiny3d_Init(YA2D_VERTEX_BUFFER_MEMORY) < 0) { ioPadEnd(); return 0; }
			tiny3d_UserViewport(1, 0, 0, // 2D position
				(float) (Video_Resolution.width / 848.0f),  (float) (Video_Resolution.height / 512.0f),   // 2D scale
				(float) (Video_Resolution.width / 1920.0f), (float) (Video_Resolution.height / 1080.0f)); // 3D scale
			
			boot_mark("04 texture pool");
			ya2d_textureMem = tiny3d_AllocTexture(FENIX_TEXTURE_BYTES);
			if (!ya2d_textureMem) { tiny3d_Exit(); ioPadEnd(); return 0; }
			ya2d_texturePointer = ya2d_textureMem;
			
			//Init dynamic memory
				init_valloc((u64)(uintptr_t)((u8 *)ya2d_textureMem + YA2D_RSX_STATIC_MEMORY_SIZE), FENIX_DYNAMIC_TEXTURE_BYTES);
			
			//Load default font
				ResetFont();
				ya2d_texturePointer =
				   (u32 *) AddFontFromBitmapArray((u8 *) console_font_16x32, (u8 *) ya2d_texturePointer, 0, 255, 16, 32, 1, BIT7_FIRST_PIXEL);
				SetCurrentFont(YA2D_DEFAULT_FONT);
				SetFontColor(0xffffffff, 0x0);
				SetFontSize(8, 12);

		//Load modules
			sysModuleLoad(SYSMODULE_PNGDEC);
			sysModuleLoad(SYSMODULE_JPGDEC);
			
		ya2d_inited = 1;
        return 1;
    }


    int ya2d_deinit()
    {
		ioPadEnd();
		tiny3d_Exit();
		//Unload modules
			sysModuleUnload(SYSMODULE_PNGDEC);
			sysModuleUnload(SYSMODULE_JPGDEC);
			ya2d_inited = 0;
        return 1;
    }


	void ya2d_readControls()
	{
		
	}

	void ya2d_error(char *t)
	{
		ya2d_screenClear(RGB(0, 50, 255)); //BSoD
		DrawFormatString(15, 15, "%s%s", t, "   -   Press HOME to exit.");
		ya2d_screenFlip();
		while(1)
		{
			sysUsleep(500);
		}
	}

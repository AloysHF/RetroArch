/* RetroArch - A frontend for libretro.
 * Copyright (C) 2010-2014 - Hans-Kristian Arntzen
 * Copyright (C) 2011-2017 - Daniel De Matteis
 *
 * RetroArch is free software: you can redistribute it and/or modify it under the terms
 * of the GNU General Public License as published by the Free Software Found-
 * ation, either version 3 of the License, or (at your option) any later version.
 *
 * RetroArch is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR
 * PURPOSE. See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with RetroArch.
 * If not, see <http://www.gnu.org/licenses/>.
 */

#include <stdint.h>
#include <stddef.h>
#include <string.h>

#ifdef HAVE_CONFIG_H
#include "../../config.h"
#endif

#ifdef VITA
#include <psp2/system_param.h>
#include <psp2/power.h>
#include <psp2/sysmodule.h>
#include <psp2/appmgr.h>
#include <psp2/apputil.h>

#include "../../bootstrap/vita/sbrk.c"

#else
#include <pspkernel.h>
#include <pspdebug.h>
#include <pspfpu.h>
#include <psppower.h>
#include <pspsdk.h>
#endif


#include <string/stdstring.h>
#include <boolean.h>
#include <file/file_path.h>
#ifndef IS_SALAMANDER
#include <lists/file_list.h>
#endif
#include <defines/psp_defines.h>

#ifdef HAVE_MENU
#include "../../menu/menu_driver.h"
#endif

#include "../frontend_driver.h"
#include "../../defaults.h"
#include "../../file_path_special.h"
#include "../../paths.h"
#include "../../retroarch.h"
#include "../../verbosity.h"

#ifdef VITA
#include <stdio.h>
#include <stdlib.h>
#include <lists/dir_list.h>
#include "../../psv_core_setup.h"
#endif

#if !defined(IS_SALAMANDER) && defined(HAVE_NETWORKING)
#include "../../network/netplay/netplay.h"
#endif

#if defined(PSP) && defined(HAVE_KERNEL_PRX)
#include "../../bootstrap/psp1/kernel_functions.h"
#endif

#if defined(HAVE_VITAGLES)
#include "../../gfx/drivers_context/vita_pib/include/pib.h"
#include <compat/strl.h>
#endif

#ifndef VITA
PSP_MODULE_INFO("RetroArch", 0, 1, 1);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER|THREAD_ATTR_VFPU);
#endif

#ifdef SCE_LIBC_SIZE
unsigned int sceLibcHeapSize            = SCE_LIBC_SIZE;
#endif

static char eboot_path[512]             = {0};
static char user_path[512]              = {0};
static enum frontend_fork psp_fork_mode = FRONTEND_FORK_NONE;


#ifdef VITA
#define PSV_CORE_ROOT_DIR "ux0:/retrovita"
#define PSV_CORE_SYSTEM_DIR PSV_CORE_ROOT_DIR "/bios"

static bool psv_cfg_line_matches_key(const char *line, size_t len,
      const char *key)
{
   size_t i = 0;
   size_t k = strlen(key);
   while (i < len && (line[i] == ' ' || line[i] == '\t'))
      i++;
   if (i + k > len || memcmp(line + i, key, k) != 0)
      return false;
   i += k;
   while (i < len && (line[i] == ' ' || line[i] == '\t'))
      i++;
   return (i < len && line[i] == '=');
}

static void psv_cfg_ensure_lines(const char *path,
      const char *const *keys, const char *const *values, size_t count)
{
   FILE *f = fopen(path, "rb");
   char *src = NULL;
   char *dst = NULL;
   size_t src_len = 0;
   size_t out_len = 0;
   size_t cap;
   size_t i;
   bool done[8] = {false};

   if (count > 8)
      count = 8;

   if (f)
   {
      long size;
      if (fseek(f, 0, SEEK_END) == 0 && (size = ftell(f)) >= 0)
      {
         src_len = (size_t)size;
         if (src_len > 0)
         {
            src = (char*)malloc(src_len + 1);
            if (src)
            {
               rewind(f);
               if (fread(src, 1, src_len, f) != src_len)
               {
                  free(src);
                  src = NULL;
                  src_len = 0;
               }
               else
                  src[src_len] = '\0';
            }
         }
      }
      fclose(f);
   }

   cap = src_len + (count + 1) * 160 + 64;
   dst = (char*)malloc(cap);
   if (!dst)
   {
      free(src);
      return;
   }

   if (src && src_len > 0)
   {
      const char *p = src;
      const char *end = src + src_len;
      while (p < end)
      {
         const char *nl = (const char*)memchr(p, '\n', (size_t)(end - p));
         size_t ll = nl ? (size_t)(nl - p + 1) : (size_t)(end - p);
         size_t text_len = nl ? ll - 1 : ll;
         bool matched = false;
         if (text_len && p[text_len - 1] == '\r')
            text_len--;
         for (i = 0; i < count; i++)
         {
            if (!done[i] && psv_cfg_line_matches_key(p, text_len, keys[i]))
            {
               size_t vl = strlen(values[i]);
               if (out_len + vl + 1 < cap)
               {
                  memcpy(dst + out_len, values[i], vl);
                  out_len += vl;
                  dst[out_len++] = '\n';
               }
               done[i] = true;
               matched = true;
               break;
            }
         }
         if (!matched && out_len + ll + 1 < cap)
         {
            memcpy(dst + out_len, p, ll);
            out_len += ll;
            if (!nl)
               dst[out_len++] = '\n';
         }
         p += ll;
      }
      if (out_len > 0 && dst[out_len - 1] != '\n' && out_len + 1 < cap)
         dst[out_len++] = '\n';
   }
   for (i = 0; i < count; i++)
   {
      if (!done[i])
      {
         size_t vl = strlen(values[i]);
         if (out_len + vl + 1 < cap)
         {
            memcpy(dst + out_len, values[i], vl);
            out_len += vl;
            dst[out_len++] = '\n';
         }
      }
   }

   f = fopen(path, "wb");
   if (f)
   {
      fwrite(dst, 1, out_len, f);
      fclose(f);
   }
   free(dst);
   free(src);
}

static void psv_json_write_string(FILE *f, const char *s)
{
   fputc('"', f);
   for (; s && *s; s++)
   {
      unsigned char c = (unsigned char)*s;
      if (c == '"' || c == '\\')
      {
         fputc('\\', f);
         fputc(c, f);
      }
      else if (c == '\n')
         fputs("\\n", f);
      else if (c == '\r')
         fputs("\\r", f);
      else if (c == '\t')
         fputs("\\t", f);
      else if (c >= 0x20)
         fputc(c, f);
   }
   fputc('"', f);
}

static void psv_copy_string(char *dst, size_t dst_len, const char *src)
{
   size_t i = 0;
   if (!dst_len)
      return;
   if (src)
   {
      while (src[i] && i + 1 < dst_len)
      {
         dst[i] = src[i];
         i++;
      }
   }
   dst[i] = '\0';
}

static void psv_playlist_label(const char *rel, char *out, size_t out_len)
{
   const char *base;
   const char *dot;
   size_t n;
   if (!out_len)
      return;
   if (!rel || !*rel)
   {
      psv_copy_string(out, out_len, "Game");
      return;
   }
   base = strrchr(rel, '/');
   base = base ? base + 1 : rel;
   dot = strrchr(base, '.');
   n = dot ? (size_t)(dot - base) : strlen(base);
   while (n > 0 && (base[n - 1] == ' ' || base[n - 1] == '\t'))
      n--;
   if (n >= out_len)
      n = out_len - 1;
   if (n == 0)
   {
      psv_copy_string(out, out_len, "Game");
      return;
   }
   memcpy(out, base, n);
   out[n] = '\0';
}

static void psv_mkdir_p(const char *path)
{
   char buf[PATH_MAX_LENGTH];
   size_t i;
   size_t len;

   if (!path || !path[0])
      return;
   len = strlen(path);
   if (len >= sizeof(buf))
      return;
   memcpy(buf, path, len + 1);
   for (i = 1; i < len; i++)
   {
      if (buf[i] == '/' || buf[i] == '\\')
      {
         buf[i] = '\0';
         if (buf[i - 1] != ':')
            path_mkdir(buf);
         buf[i] = '/';
      }
   }
   path_mkdir(buf);
}

static void psv_core_prepare_config(void)
{
   static const char *const cfg_keys[] = {
      "video_driver",
      "always_reload_core_on_run_content",
      "libretro_path",
      "menu_navigation_browser_filter_supported_extensions_enable",
      "system_directory"
   };
   static const char *const cfg_vals[] = {
      "video_driver = \"gl\"",
      "always_reload_core_on_run_content = \"false\"",
      "libretro_path = \"builtin\"",
      "menu_navigation_browser_filter_supported_extensions_enable = \"false\"",
      "system_directory = \"" PSV_CORE_SYSTEM_DIR "\""
   };
   static const char *const sal_keys[] = { "libretro_path" };
   static const char *const sal_vals[] = { "libretro_path = \"app0:/builtin\"" };
   char config_dir[PATH_MAX_LENGTH];
   char salamander_path[PATH_MAX_LENGTH];

   if (!g_defaults.path_config[0])
      return;

   fill_pathname_parent_dir(config_dir, g_defaults.path_config,
         sizeof(config_dir));
   if (config_dir[0] && !path_is_directory(config_dir))
      path_mkdir(config_dir);

   psv_cfg_ensure_lines(g_defaults.path_config, cfg_keys, cfg_vals, 5);
   psv_mkdir_p(PSV_CORE_SYSTEM_DIR);

   fill_pathname_resolve_relative(salamander_path, g_defaults.path_config,
         FILE_PATH_SALAMANDER_CONFIG, sizeof(salamander_path));
   psv_cfg_ensure_lines(salamander_path, sal_keys, sal_vals, 1);
}

static void psv_core_scan_games(void)
{
   char playlist_path[PATH_MAX_LENGTH];
   struct string_list *list;
   FILE *f;
   size_t i;
   size_t root_len = strlen(PSV_CORE_GAME_DIR);
   size_t entries = 0;
   bool first = true;

   psv_mkdir_p(PSV_CORE_ROOT_DIR);
   psv_mkdir_p(PSV_CORE_GAME_DIR);

   if (!g_defaults.dirs[DEFAULT_DIR_PLAYLIST][0])
      return;
   path_mkdir(g_defaults.dirs[DEFAULT_DIR_PLAYLIST]);

   fill_pathname_join(playlist_path, g_defaults.dirs[DEFAULT_DIR_PLAYLIST],
         PSV_CORE_PLAYLIST_FILE, sizeof(playlist_path));

   list = dir_list_new(PSV_CORE_GAME_DIR, PSV_CORE_GAME_EXTENSIONS,
         false, false, false, true);
   if (!list || list->size == 0)
   {
      if (list)
         dir_list_free(list);
      remove(playlist_path);
      return;
   }

   f = fopen(playlist_path, "wb");
   if (!f)
   {
      dir_list_free(list);
      return;
   }

   fputs("{\n   \"version\": \"1.5\",\n"
         "   \"default_core_path\": \"builtin\",\n"
         "   \"default_core_name\": ", f);
   psv_json_write_string(f, PSV_CORE_NAME);
   fputs(",\n   \"label_display_mode\": 0,\n"
         "   \"right_thumbnail_mode\": 0,\n"
         "   \"left_thumbnail_mode\": 0,\n"
         "   \"sort_mode\": 0,\n"
         "   \"items\": [\n", f);

   for (i = 0; i < list->size; i++)
   {
      const char *full = list->elems[i].data;
      const char *rel;
      char label[256];

      if (!full || !*full)
         continue;

      rel = full;
      if (strncmp(full, PSV_CORE_GAME_DIR, root_len) == 0)
      {
         rel = full + root_len;
         while (*rel == '/' || *rel == '\\')
            rel++;
      }
      psv_playlist_label(rel, label, sizeof(label));

      if (!first)
         fputs(",\n", f);
      first = false;
      entries++;

      fputs("      {\n         \"path\": ", f);
      psv_json_write_string(f, full);
      fputs(",\n         \"label\": ", f);
      psv_json_write_string(f, label);
      fputs(",\n         \"core_path\": \"builtin\",\n"
            "         \"core_name\": ", f);
      psv_json_write_string(f, PSV_CORE_NAME);
      fputs(",\n         \"crc32\": \"00000000|00000000\",\n"
            "         \"db_name\": ", f);
      psv_json_write_string(f, PSV_CORE_PLAYLIST_FILE);
      fputs("\n      }", f);
   }

   fputs("\n   ]\n}\n", f);
   fclose(f);
   dir_list_free(list);

   RARCH_LOG("[PS Vita] Scanned \"%s\": %u game(s) in \"%s\".\n",
         PSV_CORE_GAME_DIR, (unsigned)entries, playlist_path);
}
#endif

static void frontend_psp_get_env_settings(int *argc, char *argv[],
      void *args, void *params_data)
{
#ifndef IS_SALAMANDER
   struct rarch_main_wrap *params = (struct rarch_main_wrap*)params_data;
#endif

#ifdef VITA
   strlcpy_lit(eboot_path, "app0:/", sizeof(eboot_path));
   strlcpy_lit(user_path, "ux0:/data/retroarch/", sizeof(user_path));

   strlcpy(g_defaults.dirs[DEFAULT_DIR_PORT], eboot_path,
      sizeof(g_defaults.dirs[DEFAULT_DIR_PORT]));
   /* bundle data*/
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_CORE],
      g_defaults.dirs[DEFAULT_DIR_PORT], "",
      sizeof(g_defaults.dirs[DEFAULT_DIR_CORE]));
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_CORE_INFO],
      g_defaults.dirs[DEFAULT_DIR_PORT], "info",
      sizeof(g_defaults.dirs[DEFAULT_DIR_CORE_INFO]));
   /* user data*/
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_ASSETS], user_path, "assets",
      sizeof(g_defaults.dirs[DEFAULT_DIR_ASSETS]));
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_DATABASE], user_path,
      "database/rdb", sizeof(g_defaults.dirs[DEFAULT_DIR_DATABASE]));
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_CHEATS], user_path, "cheats",
      sizeof(g_defaults.dirs[DEFAULT_DIR_CHEATS]));
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_MENU_CONFIG], user_path,
      "config", sizeof(g_defaults.dirs[DEFAULT_DIR_MENU_CONFIG]));
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_CORE_ASSETS], user_path,
      "downloads", sizeof(g_defaults.dirs[DEFAULT_DIR_CORE_ASSETS]));
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_PLAYLIST], user_path,
      "playlists", sizeof(g_defaults.dirs[DEFAULT_DIR_PLAYLIST]));
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_REMAP], g_defaults.dirs[DEFAULT_DIR_MENU_CONFIG],
      "remaps", sizeof(g_defaults.dirs[DEFAULT_DIR_REMAP]));
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_SRAM], user_path,
      "savefiles", sizeof(g_defaults.dirs[DEFAULT_DIR_SRAM]));
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_SAVESTATE], user_path,
      "savestates", sizeof(g_defaults.dirs[DEFAULT_DIR_SAVESTATE]));
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_SYSTEM], user_path, "system",
      sizeof(g_defaults.dirs[DEFAULT_DIR_SYSTEM]));
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_CACHE], user_path, "temp",
      sizeof(g_defaults.dirs[DEFAULT_DIR_CACHE]));
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_OVERLAY], user_path,
      "overlays", sizeof(g_defaults.dirs[DEFAULT_DIR_OVERLAY]));
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_THUMBNAILS], user_path,
      "thumbnails", sizeof(g_defaults.dirs[DEFAULT_DIR_THUMBNAILS]));
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_LOGS], user_path, "logs",
      sizeof(g_defaults.dirs[DEFAULT_DIR_LOGS]));
   strlcpy(g_defaults.dirs[DEFAULT_DIR_CONTENT_HISTORY], user_path,
      sizeof(g_defaults.dirs[DEFAULT_DIR_CONTENT_HISTORY]));
   fill_pathname_join(g_defaults.path_config, user_path, FILE_PATH_MAIN_CONFIG,
      sizeof(g_defaults.path_config));

   psv_core_prepare_config();
   psv_core_scan_games();
#else
   strlcpy(eboot_path, argv[0], sizeof(eboot_path));
   /* for PSP, use uppercase directories, and no trailing slashes
      otherwise mkdir fails */
   /* Derive the user data root from the storage device RetroArch was
      launched from (such as "ms0:/" or "ef0:/" on PSP Go). That way user 
      data follows the binary instead of being hardcoded to ms0: */
   if (strlen(eboot_path) >= 5 && eboot_path[4] == '/')
   {
      strlcpy(user_path, eboot_path, sizeof(user_path));
      user_path[5] = '\0';
   }
   else
      strlcpy_lit(user_path, "ms0:/", sizeof(user_path));
   strlcat(user_path, "PSP/RETROARCH", sizeof(user_path));
   RARCH_LOG("[PSP]: Using %s for user data.\n", user_path);

   fill_pathname_basedir(g_defaults.dirs[DEFAULT_DIR_PORT], argv[0],
      sizeof(g_defaults.dirs[DEFAULT_DIR_PORT]));
   /* bundle data*/
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_CORE],
      g_defaults.dirs[DEFAULT_DIR_PORT], "CORES",
      sizeof(g_defaults.dirs[DEFAULT_DIR_CORE]));
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_CORE_INFO],
      g_defaults.dirs[DEFAULT_DIR_PORT], "INFO",
      sizeof(g_defaults.dirs[DEFAULT_DIR_CORE_INFO]));
   /* user data */
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_CHEATS], user_path, "CHEATS",
      sizeof(g_defaults.dirs[DEFAULT_DIR_CHEATS]));
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_MENU_CONFIG], user_path,
      "CONFIG", sizeof(g_defaults.dirs[DEFAULT_DIR_MENU_CONFIG]));
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_CORE_ASSETS], user_path,
      "DOWNLOADS", sizeof(g_defaults.dirs[DEFAULT_DIR_CORE_ASSETS]));
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_PLAYLIST], user_path,
      "PLAYLISTS", sizeof(g_defaults.dirs[DEFAULT_DIR_PLAYLIST]));
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_REMAP],
      g_defaults.dirs[DEFAULT_DIR_MENU_CONFIG], "REMAPS",
      sizeof(g_defaults.dirs[DEFAULT_DIR_REMAP]));
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_SRAM], user_path,
      "SAVEFILES", sizeof(g_defaults.dirs[DEFAULT_DIR_SRAM]));
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_SAVESTATE], user_path,
      "SAVESTATES", sizeof(g_defaults.dirs[DEFAULT_DIR_SAVESTATE]));
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_SCREENSHOT], user_path,
      "SCREENSHOTS", sizeof(g_defaults.dirs[DEFAULT_DIR_SCREENSHOT]));
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_SYSTEM], user_path, "SYSTEM",
      sizeof(g_defaults.dirs[DEFAULT_DIR_SYSTEM]));
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_LOGS], user_path, "LOGS",
      sizeof(g_defaults.dirs[DEFAULT_DIR_LOGS]));
   fill_pathname_join(g_defaults.dirs[DEFAULT_DIR_CACHE], user_path, "TEMP",
      sizeof(g_defaults.dirs[DEFAULT_DIR_CACHE]));
   strlcpy(g_defaults.dirs[DEFAULT_DIR_CONTENT_HISTORY], user_path,
      sizeof(g_defaults.dirs[DEFAULT_DIR_CONTENT_HISTORY]));
   fill_pathname_join(g_defaults.path_config, user_path, FILE_PATH_MAIN_CONFIG,
      sizeof(g_defaults.path_config));
#endif

#ifndef IS_SALAMANDER
   if (params && *argc > 1 && (argv[1] && *argv[1]))
#ifdef HAVE_NETWORKING
   /* If the process was forked for netplay purposes,
      DO NOT touch the arguments. */
   if (!string_is_equal(argv[1], "-H") && !string_is_equal(argv[1], "-C"))
#endif
   {
      params->content_path  = argv[1];
      params->sram_path     = NULL;
      params->state_path    = NULL;
      params->config_path   = NULL;
      params->libretro_path = NULL;
      params->flags        &= ~(RARCH_MAIN_WRAP_FLAG_VERBOSE
                              | RARCH_MAIN_WRAP_FLAG_NO_CONTENT);
      params->flags        |=   RARCH_MAIN_WRAP_FLAG_TOUCHED;
   }

   dir_check_defaults("custom.ini");
#endif
}

static void frontend_psp_deinit(void *data)
{
   (void)data;
}

static void frontend_psp_shutdown(bool unused)
{
   (void)unused;
#ifdef VITA
   //sceKernelExitProcess(0);
   return;
#else
   exit(0);
#endif
}

#ifndef VITA
static int exit_callback(int arg1, int arg2, void *common)
{
   frontend_psp_deinit(NULL);
   frontend_psp_shutdown(false);
   return 0;
}

static int callback_thread(SceSize args, void *argp)
{
   int cbid = sceKernelCreateCallback("Exit callback", exit_callback, NULL);
   sceKernelRegisterExitCallback(cbid);
   sceKernelSleepThreadCB();

   return 0;
}

static int setup_callback(void)
{
   int thread_id = sceKernelCreateThread("update_thread",
         callback_thread, 0x11, 0xFA0, 0, 0);

   if (thread_id >= 0)
      sceKernelStartThread(thread_id, 0, 0);

   return thread_id;
}
#endif

static void frontend_psp_init(void *data)
{
#ifndef IS_SALAMANDER

#ifdef VITA
   scePowerSetArmClockFrequency(444);
   scePowerSetBusClockFrequency(222);
   scePowerSetGpuClockFrequency(222);
   scePowerSetGpuXbarClockFrequency(166);
   sceSysmoduleLoadModule(SCE_SYSMODULE_NET);

   SceAppUtilInitParam appUtilParam;
   SceAppUtilBootParam appUtilBootParam;
   memset(&appUtilParam, 0, sizeof(SceAppUtilInitParam));
   memset(&appUtilBootParam, 0, sizeof(SceAppUtilBootParam));
   sceAppUtilInit(&appUtilParam, &appUtilBootParam);
#if defined(HAVE_VITAGLES)
   if (pibInit(PIB_SHACCCG|PIB_ENABLE_MSAA|PIB_GET_PROC_ADDR_CORE))
      return;
#endif
#else
   /* initialize debug screen */
   pspDebugScreenInit();
   pspDebugScreenClear();

   setup_callback();

   pspFpuSetEnable(0); /* disable FPU exceptions */
   scePowerSetClockFrequency(333,333,166);
#endif
#endif

#if defined(PSP) && defined(HAVE_KERNEL_PRX)
   pspSdkLoadStartModule("kernel_functions.prx", PSP_MEMORY_PARTITION_KERNEL);
#endif
}

static void frontend_psp_exec(const char *path, bool should_load_game)
{
#if defined(PSP)
#ifdef HAVE_KERNEL_PRX
   char    argp[PATH_MAX_LENGTH];
   SceSize args = strlcpy(argp, eboot_path, sizeof(argp)) + 1;

#ifndef IS_SALAMANDER
   if (args < sizeof(argp) && should_load_game)
   {
      const char *content = path_get(RARCH_PATH_CONTENT);
      if (content && *content)
         args += strlcpy(argp + args, content, sizeof(argp) - args) + 1;
   }
#endif

   if (args > sizeof(argp))
      args = sizeof(argp);

   exitspawn_kernel(path, args, argp);
#endif
#elif defined(VITA)
#ifndef IS_SALAMANDER
#ifdef HAVE_NETWORKING
   char *arg_data[NETPLAY_FORK_MAX_ARGS];
#else
   char *arg_data[2];
#endif
   char game_path[PATH_MAX_LENGTH];
#else
   char *arg_data[2];
   char boot_params[PATH_MAX_LENGTH];
#endif

   arg_data[0] = NULL;

#ifndef IS_SALAMANDER
   if (should_load_game)
   {
      const char *content = path_get(RARCH_PATH_CONTENT);

#ifdef HAVE_NETWORKING
      if (!netplay_driver_ctl(RARCH_NETPLAY_CTL_GET_FORK_ARGS,
            (void*)arg_data))
#endif
      if (content && *content)
      {
         strlcpy(game_path, content, sizeof(game_path));
         arg_data[0] = game_path;
         arg_data[1] = NULL;
      }
   }
#else
   sceAppMgrGetAppParam(boot_params);
   if (strstr(boot_params, "psgm:play"))
   {
      char *param1 = strstr(boot_params, "&param=");
      char *param2 = strstr(boot_params, "&param2=");

      if (param1 && param2)
      {
         char *delim;

         param1 += STRLEN_CONST("&param=");
         param2 += STRLEN_CONST("&param2=");

         delim = strchr(param1, '&');
         if (delim)
            *delim = '\0';
         delim = strchr(param2, '&');
         if (delim)
            *delim = '\0';

         if (param1 && *param1)
         {
            path = param1;

            if (param2 && *param2)
            {
               arg_data[0] = param2;
               arg_data[1] = NULL;
            }
         }
      }
   }
#endif
   sceAppMgrLoadExec(path, arg_data[0] ? arg_data : NULL, NULL);
#endif
}

#ifndef IS_SALAMANDER
static bool frontend_psp_set_fork(enum frontend_fork fork_mode)
{
   switch (fork_mode)
   {
      case FRONTEND_FORK_CORE:
         psp_fork_mode  = fork_mode;
         break;
      case FRONTEND_FORK_CORE_WITH_ARGS:
         psp_fork_mode  = fork_mode;
         break;
      case FRONTEND_FORK_RESTART:
         /* NOTE: We don't implement Salamander, so just turn
          * this into FRONTEND_FORK_CORE. */
         psp_fork_mode  = FRONTEND_FORK_CORE;
         break;
      case FRONTEND_FORK_NONE:
      default:
         return false;
   }

   return true;
}
#endif

static void frontend_psp_exitspawn(char *s, size_t len, char *args)
{
   bool should_load_content = false;
#ifndef IS_SALAMANDER
   if (psp_fork_mode == FRONTEND_FORK_NONE)
      return;

   switch (psp_fork_mode)
   {
      case FRONTEND_FORK_CORE_WITH_ARGS:
         should_load_content = true;
         break;
      case FRONTEND_FORK_NONE:
      default:
         break;
   }
#endif
   frontend_psp_exec(s, should_load_content);
}

static enum frontend_powerstate frontend_psp_get_powerstate(int *seconds, int *percent)
{
   enum frontend_powerstate ret = FRONTEND_POWERSTATE_NONE;
#ifndef VITA
   int battery                  = scePowerIsBatteryExist();
#endif
   int plugged                  = scePowerIsPowerOnline();
   int charging                 = scePowerIsBatteryCharging();

   *percent = scePowerGetBatteryLifePercent();
   *seconds = scePowerGetBatteryLifeTime() * 60;

#ifndef VITA
   if (!battery)
   {
      ret = FRONTEND_POWERSTATE_NO_SOURCE;
      *seconds = -1;
      *percent = -1;
   }
   else
#endif
   if (charging)
      ret = FRONTEND_POWERSTATE_CHARGING;
   else if (plugged)
      ret = FRONTEND_POWERSTATE_CHARGED;
   else
      ret = FRONTEND_POWERSTATE_ON_POWER_SOURCE;

   return ret;
}

enum frontend_architecture frontend_psp_get_arch(void)
{
#ifdef VITA
   return FRONTEND_ARCH_ARMV7;
#else
   return FRONTEND_ARCH_MIPS;
#endif
}

static int frontend_psp_parse_drive_list(void *data, bool load_content)
{
#ifndef IS_SALAMANDER
   file_list_t *list = (file_list_t*)data;
   enum msg_hash_enums enum_idx = load_content ?
      MENU_ENUM_LABEL_FILE_DETECT_CORE_LIST_PUSH_DIR :
      MENU_ENUM_LABEL_FILE_BROWSER_DIRECTORY;

#ifdef VITA
   menu_entries_append(list,
         "app0:/",
         msg_hash_to_str(MENU_ENUM_LABEL_FILE_DETECT_CORE_LIST_PUSH_DIR),
         enum_idx,
         FILE_TYPE_DIRECTORY, 0, 0, NULL);
   menu_entries_append(list,
         "ur0:/",
         msg_hash_to_str(MENU_ENUM_LABEL_FILE_DETECT_CORE_LIST_PUSH_DIR),
         enum_idx,
         FILE_TYPE_DIRECTORY, 0, 0, NULL);
   menu_entries_append(list,
         "ux0:/",
         msg_hash_to_str(MENU_ENUM_LABEL_FILE_DETECT_CORE_LIST_PUSH_DIR),
         enum_idx,
         FILE_TYPE_DIRECTORY, 0, 0, NULL);
   menu_entries_append(list,
         "uma0:/",
         msg_hash_to_str(MENU_ENUM_LABEL_FILE_DETECT_CORE_LIST_PUSH_DIR),
         enum_idx,
         FILE_TYPE_DIRECTORY, 0, 0, NULL);
   menu_entries_append(list,
         "imc0:/",
         msg_hash_to_str(MENU_ENUM_LABEL_FILE_DETECT_CORE_LIST_PUSH_DIR),
         enum_idx,
         FILE_TYPE_DIRECTORY, 0, 0, NULL);
#else
   menu_entries_append(list,
         "ms0:/",
         msg_hash_to_str(MENU_ENUM_LABEL_FILE_DETECT_CORE_LIST_PUSH_DIR),
         enum_idx,
         FILE_TYPE_DIRECTORY, 0, 0, NULL);
   menu_entries_append(list,
         "ef0:/",
         msg_hash_to_str(MENU_ENUM_LABEL_FILE_DETECT_CORE_LIST_PUSH_DIR),
         enum_idx,
         FILE_TYPE_DIRECTORY, 0, 0, NULL);
   menu_entries_append(list,
         "host0:/",
         msg_hash_to_str(MENU_ENUM_LABEL_FILE_DETECT_CORE_LIST_PUSH_DIR),
         enum_idx,
         FILE_TYPE_DIRECTORY, 0, 0, NULL);
#endif
#endif

   return 0;
}

#ifdef VITA
enum retro_language psp_get_retro_lang_from_langid(int langid)
{
   switch (langid)
   {
   case SCE_SYSTEM_PARAM_LANG_JAPANESE:
      return RETRO_LANGUAGE_JAPANESE;
   case SCE_SYSTEM_PARAM_LANG_FRENCH:
      return RETRO_LANGUAGE_FRENCH;
   case SCE_SYSTEM_PARAM_LANG_SPANISH:
      return RETRO_LANGUAGE_SPANISH;
   case SCE_SYSTEM_PARAM_LANG_GERMAN:
      return RETRO_LANGUAGE_GERMAN;
   case SCE_SYSTEM_PARAM_LANG_ITALIAN:
      return RETRO_LANGUAGE_ITALIAN;
   case SCE_SYSTEM_PARAM_LANG_DUTCH:
      return RETRO_LANGUAGE_DUTCH;
   case SCE_SYSTEM_PARAM_LANG_PORTUGUESE_PT:
      return RETRO_LANGUAGE_PORTUGUESE_PORTUGAL;
   case SCE_SYSTEM_PARAM_LANG_RUSSIAN:
      return RETRO_LANGUAGE_RUSSIAN;
   case SCE_SYSTEM_PARAM_LANG_KOREAN:
      return RETRO_LANGUAGE_KOREAN;
   case SCE_SYSTEM_PARAM_LANG_CHINESE_T:
      return RETRO_LANGUAGE_CHINESE_TRADITIONAL;
   case SCE_SYSTEM_PARAM_LANG_CHINESE_S:
      return RETRO_LANGUAGE_CHINESE_SIMPLIFIED;
   case SCE_SYSTEM_PARAM_LANG_POLISH:
      return RETRO_LANGUAGE_POLISH;
   case SCE_SYSTEM_PARAM_LANG_PORTUGUESE_BR:
      return RETRO_LANGUAGE_PORTUGUESE_BRAZIL;
   case SCE_SYSTEM_PARAM_LANG_TURKISH:
      return RETRO_LANGUAGE_TURKISH;
   case SCE_SYSTEM_PARAM_LANG_ENGLISH_US:
   case SCE_SYSTEM_PARAM_LANG_ENGLISH_GB:
   default:
      return RETRO_LANGUAGE_ENGLISH;
   }
}

enum retro_language frontend_psp_get_user_language(void)
{
   int langid;
   sceAppUtilSystemParamGetInt(SCE_SYSTEM_PARAM_ID_LANG, &langid);
   return psp_get_retro_lang_from_langid(langid);
}

#endif

frontend_ctx_driver_t frontend_ctx_psp = {
   frontend_psp_get_env_settings,/* get_env_settings */
   frontend_psp_init,            /* init             */
   frontend_psp_deinit,          /* deinit           */
   frontend_psp_exitspawn,       /* exitspawn        */
   NULL,                         /* process_args     */
   frontend_psp_exec,            /* exec             */
#ifdef IS_SALAMANDER
   NULL,                         /* set_fork         */
#else
   frontend_psp_set_fork,        /* set_fork         */
#endif
   frontend_psp_shutdown,        /* shutdown         */
   NULL,                         /* get_name         */
   NULL,                         /* get_os           */
   NULL,                         /* content_loaded   */
   frontend_psp_get_arch,        /* get_architecture */
   frontend_psp_get_powerstate,
   frontend_psp_parse_drive_list,
   NULL,                         /* install_signal_handler */
   NULL,                         /* get_sighandler_state */
   NULL,                         /* set_sighandler_state */
   NULL,                         /* destroy_sighandler_state */
   NULL,                         /* attach_console */
   NULL,                         /* detach_console */
   NULL,                         /* get_lakka_version */
   NULL,                         /* set_screen_brightness */
   NULL,                         /* set_sustained_performance_mode */
   NULL,                         /* get_cpu_model_name */
#ifdef VITA
   frontend_psp_get_user_language, /* get_user_language */
   NULL,                         /* is_narrator_running */
   NULL,                         /* accessibility_speak */
   NULL,                         /* set_gamemode */
   NULL, /* get_display_type */
   "vita",                       /* ident */
#else
   NULL,                         /* get_user_language */
   NULL,                         /* is_narrator_running */
   NULL,                         /* accessibility_speak */
   NULL,                         /* set_gamemode */
   NULL, /* get_display_type */
   "psp",                        /* ident */
#endif
   NULL                          /* get_video_driver */
};

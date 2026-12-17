/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"
#include "dma.h"
#include "fatfs.h"
#include "sdio.h"
#include "spi.h"
#include "usart.h"
#include "usb_device.h"
#include "gpio.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include "ringbuff.h"
#include "fh_bootloader.h"
#include "fh_bl_sd.h"
#include "fh_stream.h"
#include "fh_sw_crc.h"
#include "st7789.h"
#include "usbd_cdc_if.h"
/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
#define  BB_BL_KEY_PRESSED  GPIO_PIN_SET  // 按键按下状态，GPIO读取到1
#define  BB_BL_KEY_RELEASED GPIO_PIN_RESET
/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/

/* USER CODE BEGIN PV */
extern uint8_t rxbuf_u1;
RingBuff_t Cdc_RingBuff;                 // USB CDC接收环形缓冲, CDC接收中断写入, 升级主循环读取
extern USBD_HandleTypeDef hUsbDeviceFS;  // USB设备句柄, 用于等待枚举完成
/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */
// 获取SD卡信息
// 注意: 本函数需要在f_mount()执行后再调用，因为CubeMX生成的FatFs代码, 会在f_mount()函数内对SD卡进行初始化
void SDCardInfo(void)
{
    FRESULT f_res; 
    FATFS myFatFs;
    f_res = f_mount(&myFatFs, "0:", 1);                                   // 在SD卡上挂载文件系统; 参数：文件系统对象、驱动器路径、读写模式(0只读、1读写)
    HAL_SD_CardInfoTypeDef pCardInfo = {0};                    // SD卡信息结构体
    uint8_t status = HAL_SD_GetCardState(&hsd);                // SD卡状态标志值
    if (status == HAL_SD_CARD_TRANSFER)
    {
        HAL_SD_GetCardInfo(&hsd, &pCardInfo);                  // 获取 SD 卡的信息
        printf("\r\n");
        printf("*** 获取SD卡信息 *** \r\n");
        printf("卡类型：%ld \r\n", pCardInfo.CardType);         // 类型返回：0-SDSC、1-SDHC/SDXC、3-SECURED
        printf("卡版本：%ld \r\n", pCardInfo.CardVersion);      // 版本返回：0-CARD_V1、1-CARD_V2
        printf("块数量：%ld \r\n", pCardInfo.BlockNbr);         // 可用的块数量
        printf("块大小：%ld \r\n", pCardInfo.BlockSize);        // 每个块的大小; 单位：字节
        printf("卡容量：%lu GB\r\n", (unsigned long)(((uint64_t)pCardInfo.BlockSize * pCardInfo.BlockNbr) / 1024 / 1024 / 1024));  // 计算卡的容量; 单位：GB
    }
}

// 遍历SD卡根目录
// 注意: 本函数需要在f_mount()执行后再调用，因为CubeMX生成的FatFs代码, 会在f_mount()函数内对SD卡进行初始化
void SDListRootDir(void)
{
    FRESULT res;
    DIR dir;
    FILINFO fno;
    uint32_t count = 0;

    res = f_mount(&SDFatFS, "0:", 1);          // 挂载文件系统; 参数：文件系统对象、驱动器路径、读写模式(0只读、1读写)
    if (res != FR_OK) {
        printf("挂载失败: %d\r\n", res);
        return;
    }

    res = f_opendir(&dir, "/");                // 打开根目录, 等价于 "0:/"
    if (res != FR_OK) {
        printf("打开根目录失败: %d\r\n", res);
        return;
    }

    for (;;) {
        res = f_readdir(&dir, &fno);           // 逐个读取目录项
        if (res != FR_OK || fno.fname[0] == 0) break;   // 出错或已读完(空文件名表示结束)
        if (fno.fname[0] == '.') continue;              // 跳过 . 和 ..
        if (fno.fattrib & AM_DIR) {
            printf("[目录] %s\r\n", fno.fname);
        } else {
            printf("%-32s %lu B\r\n", fno.fname, (unsigned long)fno.fsize);
        }
        count++;
    }
    f_closedir(&dir);
    printf("共 %lu 项\r\n", (unsigned long)count);
}

// 版本号格式化为 "x.y.z" (版本号格式为0x00MMmmpp)
static void format_version(char *buf, size_t len, uint32_t version)
{
    snprintf(buf, len, "v%lu.%lu.%lu",
             (unsigned long)((version >> 16) & 0xFF),
             (unsigned long)((version >> 8) & 0xFF),
             (unsigned long)(version & 0xFF));
}

// 跳转APP前的用户自定义钩子: 由fh_bl_boot()在APP指针校验通过后、关中断前调用
// 将fh_bl_hello打印的bootloader信息显示到LCD上
static void pre_app_hook(fh_bl_info_t *info)
{
    char line[40];
    char ver[12];
    uint16_t y = 5;

    ST7789_Fill_Color(BLACK); // 清屏
    ST7789_WriteString(10, y, "=== fh bootloader info ===", Font_7x10, GREEN, BLACK);
    y += 12;

    format_version(ver, sizeof(ver), info->boot_version);
    snprintf(line, sizeof(line), "BL  ver : %s", ver);
    ST7789_WriteString(10, y, line, Font_7x10, WHITE, BLACK);
    y += 12;

    snprintf(line, sizeof(line), "BL  time: %s", info->boot_build_time);
    ST7789_WriteString(10, y, line, Font_7x10, WHITE, BLACK);
    y += 12;

    snprintf(line, sizeof(line), "Upg flag: %lu", (unsigned long)info->upgrade_flag);
    ST7789_WriteString(10, y, line, Font_7x10, WHITE, BLACK);
    y += 12;

    snprintf(line, sizeof(line), "App name: %s", info->app_name);
    ST7789_WriteString(10, y, line, Font_7x10, WHITE, BLACK);
    y += 12;

    format_version(ver, sizeof(ver), info->app_version);
    snprintf(line, sizeof(line), "App ver : %s", ver);
    ST7789_WriteString(10, y, line, Font_7x10, WHITE, BLACK);
    y += 12;

    snprintf(line, sizeof(line), "App time: %s", info->app_build_time);
    ST7789_WriteString(10, y, line, Font_7x10, WHITE, BLACK);
    y += 12;

    snprintf(line, sizeof(line), "App size: %lu B", (unsigned long)info->app_size);
    ST7789_WriteString(10, y, line, Font_7x10, WHITE, BLACK);
    y += 12;

    ST7789_WriteString(10, y, "Starting APP...", Font_7x10, YELLOW, BLACK);
    HAL_Delay(1000); // 停留1秒便于查看, 按需调整
    HAL_GPIO_WritePin(LCD_BLK_GPIO_Port, LCD_BLK_Pin, GPIO_PIN_SET); 
}

// USB CDC升级: 读1字节, 返回0读到/非0暂无数据 (fh_bl_update_io 的IO回调)
static int bb_cdc_read_byte(uint8_t *byte)
{
  return (Read_RingBuff(&Cdc_RingBuff, byte) == RINGBUFF_OK) ? 0 : -1;
}

// USB CDC升级: 发送ACK, 返回0成功/非0失败; CDC发送忙(USBD_BUSY)时轮询等待
static int bb_cdc_send(uint8_t *data, uint16_t len)
{
  uint32_t tick = HAL_GetTick();
  while (CDC_Transmit_FS(data, len) != USBD_OK) {
    if (HAL_GetTick() - tick > 100) { // 100ms超时(如USB已拔出)
      return -1;
    }
  }
  return 0;
}

// 等待USB枚举完成(主机配置CDC设备), 超时返回-1
// 等待期间若串口收到数据则立即返回-1回退UART, 避免UART环形缓冲溢出
static int bb_bl_usb_wait_ready(uint32_t timeout_ms)
{
  uint32_t tick = HAL_GetTick();
  while (HAL_GetTick() - tick < timeout_ms) {
    if (hUsbDeviceFS.dev_state == USBD_STATE_CONFIGURED) {
      return 0;
    }
    if (Uart1_RingBuff.Lenght > 0) { // 串口有数据, 上位机走的是UART
      return -1;
    }
    HAL_Delay(10);
  }
  return -1;
}

fh_bl_upgrade_type_e bb_bl_upgrade_check(fh_bl_info_t *info)
{
  if (HAL_GPIO_ReadPin(key_GPIO_Port, key_Pin) == BB_BL_KEY_PRESSED) { // 按住按键开机
    if (FH_BL_UPGRADE_TYPE_SD == fh_bl_sd_upgrade_check(info)) {
      printf("SD card upgrade detected\r\n");
      return FH_BL_UPGRADE_TYPE_SD;
    }
    // USB检测电路不可用, 改用USB枚举状态判断是否连接主机: 枚举完成(USBD_STATE_CONFIGURED)=主机在线
    else if (bb_bl_usb_wait_ready(3000) == 0) {
      printf("USB CDC upgrade detected\r\n");
      return FH_BL_UPGRADE_TYPE_USB_CDC;
    }
    else {
      printf("UART upgrade detected\r\n");
      return FH_BL_UPGRADE_TYPE_UART; // 3秒内未枚举成功, 回退UART升级
    }
  }
  return FH_BL_UPGRADE_TYPE_NONE; // 正常启动
}

int bb_bl_upgrade_exe(size_t *app_size, fh_bl_upgrade_type_e upgrade_type)
{
  switch (upgrade_type)
  {
  case FH_BL_UPGRADE_TYPE_SD:
    return fh_bl_sd_upgrade(app_size);
  case FH_BL_UPGRADE_TYPE_USB_CDC:
    if (bb_bl_usb_wait_ready(3000) != 0) { // 等待USB枚举完成, 超时失败→上层软重启
      return -1;
    }
    // 注意: 不要向CDC发送任何ASCII横幅! 主机用fh_stream状态机解析CDC数据,
    // 横幅中若含0x55字节(如大写'U')会被误判为帧头, 吞掉后续的ACK帧导致升级失败
    return fh_bl_update_io(app_size, bb_cdc_read_byte, bb_cdc_send); // 复用与UART完全相同的fh_stream升级状态机
  default:
    return -1;
  }
}

/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{

  /* USER CODE BEGIN 1 */

  /* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_SYSCLK;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_HSI;
  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_5) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_DMA_Init();
  MX_USART1_UART_Init();
  MX_SDIO_SD_Init();
  MX_FATFS_Init();
  MX_USB_DEVICE_Init();
  MX_SPI1_Init();
  /* USER CODE BEGIN 2 */
  fh_stream_set_crc_func(fh_sw_crc32);
  SDCardInfo(); // 获取SD卡信息
  SDListRootDir(); // 遍历SD卡根目录
  RingBuff_Init(&Uart1_RingBuff);
  RingBuff_Init(&Cdc_RingBuff); // USB CDC接收环形缓冲
  HAL_UART_Receive_IT(&huart1, &rxbuf_u1, 1);
  ST7789_Init();
  fh_bl_register_upgrade(bb_bl_upgrade_check, bb_bl_upgrade_exe); // 注册SD卡升级源
  fh_bl_boot(pre_app_hook); // 跳转APP前会调用pre_app_hook
  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  while (1)
  {
    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
  }
  /* USER CODE END 3 */
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  LL_FLASH_SetLatency(LL_FLASH_LATENCY_3);
  while(LL_FLASH_GetLatency()!= LL_FLASH_LATENCY_3)
  {
  }
  LL_PWR_SetRegulVoltageScaling(LL_PWR_REGU_VOLTAGE_SCALE1);
  LL_RCC_HSE_Enable();

   /* Wait till HSE is ready */
  while(LL_RCC_HSE_IsReady() != 1)
  {

  }
  LL_RCC_PLL_ConfigDomain_SYS(LL_RCC_PLLSOURCE_HSE, LL_RCC_PLLM_DIV_7, 336, LL_RCC_PLLP_DIV_4);
  LL_RCC_PLL_ConfigDomain_48M(LL_RCC_PLLSOURCE_HSE, LL_RCC_PLLM_DIV_7, 336, LL_RCC_PLLQ_DIV_8);
  LL_RCC_PLL_Enable();

   /* Wait till PLL is ready */
  while(LL_RCC_PLL_IsReady() != 1)
  {

  }
  while (LL_PWR_IsActiveFlag_VOS() == 0)
  {
  }
  LL_RCC_SetAHBPrescaler(LL_RCC_SYSCLK_DIV_1);
  LL_RCC_SetAPB1Prescaler(LL_RCC_APB1_DIV_2);
  LL_RCC_SetAPB2Prescaler(LL_RCC_APB2_DIV_1);
  LL_RCC_SetSysClkSource(LL_RCC_SYS_CLKSOURCE_PLL);

   /* Wait till System clock is ready */
  while(LL_RCC_GetSysClkSource() != LL_RCC_SYS_CLKSOURCE_STATUS_PLL)
  {

  }
  LL_SetSystemCoreClock(96000000);

   /* Update the time base */
  if (HAL_InitTick (TICK_INT_PRIORITY) != HAL_OK)
  {
    Error_Handler();
  }
  LL_RCC_SetTIMPrescaler(LL_RCC_TIM_PRESCALER_TWICE);
}

/* USER CODE BEGIN 4 */

/* USER CODE END 4 */

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* User can add his own implementation to report the HAL error return state */
  __disable_irq();
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}
#ifdef USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */

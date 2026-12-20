#include "main.h"
#include "init.h"
#include "uart_buffers.h"
#include "dartt.h"
#include "dartt_map.h"
#include "fds.h"
#include "persistent_settings.h"
#include <string.h>
/**
 * TODO:
 *
 * Turn this firmware into a full wifi middleman
 *
 * 1. Keep this as a template branch and tag, check out new wifi middleman branch.
 * 2. Create a dartt_map to control each external interface. Has dedicated memory for tx/rx which lives in the map. Has length argument for each buffer.
 	 	 I.e. - transfer ownership of ONLY decoded RX and tx buf to the dartt_map. Encoded RX is left separate as the async/DMA buffer
 * 3. Writes are dispatched based on len!=0. Writes are collected and dispatched in the event loop as-is
 * 4. Reads are routed to the ESP32 via UART2. Any collected read will get dispatched to the ESP32 UART as a DARTT read reply of the dartt map memory as-is.
 * 		So the ESP32 will be likely getting DARTT read replies where the payload is another DARTT read reply.
 * 		UART read reply to ESP32 is triggered by COBS framing only (no additional validation).
 * 		The DARTT payload section of the read reply will be COBS decoded, but the parent write frame will be COBS encoded.
 *
 * So the flow is:
 *
 *	//PSEUDOCODE
	while (1)
	{
		if(dartt_map.write_len != 0)
		{
			uart_write(dartt_map.write_buffer, dartt_map.write_len)
		}

		if(dartt_map.uart_decoded.len != 0)
		{
			read_reply = make_dartt_read_reply(type, dartt_map, dartt_map.uart_decoded)	//
			uart_write(read_reply)
		}
	}
 *
 * But for each interface.
 *
 * FDCAN is handled the same way - if there's a message in the mailbox passing the address filter, it gets wrapped up as a dartt read reply and dispatched.
 *
 *This means that the only valid things which can be written to the ESP32 to propagate to the controller are dartt frames. TCP or UDP will equivalently route out to USART2 dispatches.
 *The ESP32 will route replies out depending on a mode bit - we'll have to add 'async_reply_network_mode_is_tcp' to the nvs
 *
 *
 */


/*Helper function. Encode a frame received from one serial port, copy the encoded frame, and transmit it*/
int serial_forward(dma_uart_t * in, dma_uart_t * out)
{
	int rc = cobs_encode_single_buffer(&in->rx_decoded);
	if(rc != COBS_SUCCESS){return rc;}

	if(in->rx_decoded.length > out->tx_mem.size)
	{
		return DARTT_ERROR_MEMORY_OVERRUN;	//throw dartt overrun code
	}

	out->tx_mem.length = 0;
	for(size_t i = 0; i < in->rx_decoded.length; i++)	//encode is in-place - so rx_decoded now contains an encoded buffer
	{
		out->tx_mem.buf[i] = in->rx_decoded.buf[i];
		out->tx_mem.length++;
	}
	in->rx_decoded.length = 0;
	m_uart_dma_transmit(out);
	return 0;
}

/*
 * Function which pipes writes out to each address range, and pipes all reads on peripheral UART channels through UART2
 */
int handle_dartt(void)
{
	m_uart_drain_cobs_decode(&m_huart2);

	int rc = 0;
	if(m_huart2.rx_decoded.length != 0)
	{
		rc =  dartt_frame_to_payload(&m_huart2.rx_decode_alias, TYPE_SERIAL_MESSAGE, PAYLOAD_ALIAS, &m_huart2.rx_pld_msg);
		if(rc != DARTT_PROTOCOL_SUCCESS)
		{
			m_huart2.rx_decoded.length = 0;	//erase the bad message and continue
			return rc;
		}
		uint32_t addr = m_huart2.rx_pld_msg.address;

		if(addr == gl_misc_address)
		{
			//our address. route to gl_dp config map
			rc = dartt_parse_general_message(&m_huart2.rx_pld_msg, TYPE_SERIAL_MESSAGE, &gl_dp_alias, &m_huart2.tx_buf_alias);
			if(rc != DARTT_PROTOCOL_SUCCESS)
			{
				m_huart2.rx_decoded.length = 0;
				return rc;
			}
			if(m_huart2.tx_buf_alias.len != 0)
			{
				m_huart2.tx_mem.length = m_huart2.tx_buf_alias.len;
				rc = cobs_encode_single_buffer(&m_huart2.tx_mem);
				if(rc != COBS_SUCCESS)
				{
					m_huart2.rx_decoded.length = 0;
					return rc;
				}
				m_uart_dma_transmit(&m_huart2);
			}
		}
		else if(gl_dp.wifi_passthrough_en != 0)
		{
			if(addr >= gl_dp.fds.uart1_lo && addr <= gl_dp.fds.uart1_hi)
			{
				rc = serial_forward(&m_huart2, &m_huart1);
			}
			else if(addr >= gl_dp.fds.uart3_lo && addr <= gl_dp.fds.uart3_hi)
			{
				rc = serial_forward(&m_huart2, &m_huart3);	//this encodes and erases the incoming messge on uart2
			}
		}
		m_huart2.rx_decoded.length = 0;	//erase message after handling
	}
	//handle other direction - pass from 1/3 to 2
	if(gl_dp.wifi_passthrough_en != 0)
	{
		if(m_huart1.rx_decoded.length != 0)
		{
			serial_forward(&m_huart1, &m_huart2);
		}
		if(m_huart3.rx_decoded.length != 0)
		{
			serial_forward(&m_huart3, &m_huart2);
		}
	}

	return rc;
}


/**
 * @brief  The application entry point.
 * @retval int
 */
int main(void)
 {
	HAL_Init();
	SystemClock_Config();
	MX_GPIO_Init();
	MX_DMA_Init();
	MX_TIM1_Init();
	load_flash_params();
	MX_TIM2_Init();
	MX_SPI1_Init();
	MX_USART2_UART_Init();
	MX_FDCAN1_Init();
	MX_I2S2_Init();
	MX_USART1_UART_Init();
	MX_USART3_UART_Init();
	gl_dp.led_state = 1;
	while (1)
	{
		handle_dartt();
		HAL_GPIO_WritePin(LED_GPIO_Port, LED_Pin, gl_dp.led_state);
	}
	//socat TCP-LISTEN:8097,fork,reuseaddr TCP:100.114.84.20:8096
}


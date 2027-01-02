#pragma once

#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

#ifndef NS_SWIFT_SENDABLE
#define NS_SWIFT_SENDABLE
#endif

/// Objective-C++ 桥接层：把 tefdeck_core 的 C++17 状态机、网络音频、
/// 扫频与 DSP Ring IQ 能力暴露给 SwiftUI。所有方法线程安全。
NS_SWIFT_SENDABLE
@interface TEFDeckCoreBridge : NSObject

+ (instancetype)shared;

/// 完整状态快照（JSON 字符串，供 Swift JSONSerialization 解析）。
- (NSString *)snapshotJSON;
/// DSP Ring IQ 瀑布数据（Float32，行优先，宽度 = dsp_spectrum.waterfall_cols）。
- (NSData *)dspWaterfallData;
/// DSP Ring IQ 网页同款归一化瀑布数据（UInt8 0..255，行优先，宽度 = profile_points = 501）。
- (NSData *)dspWaterfallNormData;
/// 实时音频频谱瀑布数据（Float32，行优先，宽度 = audio_spectrum.waterfall_cols，0–16 kHz）。
- (NSData *)audioWaterfallData;
/// 设置频谱来源偏好：auto / direct_if_40k / usb_iq_48k / audio_fft / audio_iq。
- (void)setSpectrumSourceSelection:(NSString *)selection;
/// 清空机内直采与音频频谱的历史瀑布（切源清屏）。
- (void)clearSpectrumHistory;

#pragma mark - 连接

- (BOOL)connectHost:(NSString *)host
               port:(NSInteger)port
           password:(NSString *)password
          guestOnly:(BOOL)guestOnly
      autoReconnect:(BOOL)autoReconnect
          profileId:(NSString *)profileId
        profileName:(NSString *)profileName;
- (void)reconnectNow;
- (void)cancelReconnect;
- (void)disconnect;
- (void)requestStop;

#pragma mark - 调谐与控制

- (BOOL)tuneHz:(int64_t)hz;
- (BOOL)tuneKhz:(int32_t)khz;
- (int64_t)parseFrequencyInput:(NSString *)text band:(NSString *)band extended:(BOOL)extended;
- (BOOL)setBandName:(NSString *)name;
- (BOOL)setDemodName:(NSString *)name;
- (BOOL)setBandwidthHz:(NSInteger)hz;
- (BOOL)setVolume:(NSInteger)volume;
- (BOOL)setDeemphasis:(NSInteger)value;
- (BOOL)setSquelch:(NSInteger)value;
- (BOOL)setAgc:(NSInteger)value;
- (BOOL)setOutputMode:(NSInteger)mode;
- (BOOL)setSsbAgcFast:(BOOL)fast;
- (BOOL)setPolarMode:(NSInteger)mode;
- (BOOL)setSamSide:(NSInteger)side;
- (BOOL)setAutoSquelch:(BOOL)enabled;
- (BOOL)setMuteTuning:(BOOL)noMute;
- (BOOL)setStepHz:(NSInteger)hz;
- (BOOL)seekDirection:(NSInteger)direction;
- (BOOL)sendRaw:(NSString *)line;

#pragma mark - 扫频

- (BOOL)startScanFrom:(int32_t)fromKhz
                   to:(int32_t)toKhz
                 step:(int32_t)stepKhz
          bandwidthHz:(NSInteger)bwHz
               repeat:(BOOL)repeat;
- (BOOL)stopScan;
- (void)clearScanData;
- (BOOL)tuneToScanFrequency:(int32_t)freqKhz;
- (void)setScanMaxHold:(BOOL)enabled;

#pragma mark - DSP Ring IQ

- (BOOL)requestIqRead:(NSInteger)pairs;
- (BOOL)requestIqStream:(NSInteger)blocks;
- (BOOL)requestIqStop;

#pragma mark - 网络音频

- (BOOL)startNetAudioMode:(NSInteger)mode url:(NSString *)url rtpPort:(NSInteger)rtpPort password:(NSString *)password;
- (void)requestStopNetAudio;
- (void)stopNetAudio;
/// 供 AVAudioSourceNode 音频渲染线程拉取交错立体声 float32 帧。
- (NSInteger)readNetAudioFrames:(float *)out maxFrames:(NSInteger)maxFrames;

#pragma mark - 收藏与主机

- (BOOL)addFavoriteName:(NSString *)name
                freqKhz:(int32_t)freqKhz
                  demod:(NSString *)demod
              bandwidth:(NSInteger)bandwidth;
- (BOOL)removeFavoriteId:(NSString *)favoriteId;

- (NSString *)saveServerProfileId:(NSString *)profileId
                             name:(NSString *)name
                             host:(NSString *)host
                             port:(NSInteger)port
                         password:(NSString *)password
                        guestOnly:(BOOL)guestOnly
                    autoReconnect:(BOOL)autoReconnect
                             note:(NSString *)note
                        audioMode:(NSString *)audioMode
                          audioUrl:(NSString *)audioUrl
                          rtpPort:(NSInteger)rtpPort;
- (BOOL)removeServerProfileId:(NSString *)profileId;
- (void)touchServerProfileId:(NSString *)profileId rttMs:(NSInteger)rttMs;

@end

NS_ASSUME_NONNULL_END

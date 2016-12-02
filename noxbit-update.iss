#include "it_download.iss"

#define AppVendor 		"NoxBit"
#define AppName 		"NoxBit"
#define AppPublisher 	"NoxBit"
#define AppURL 			"https://noxbit.com"
#define AppSupportURL 	"https://noxbit.com/#contacts"
#define AppUpdatesURL 	"https://noxbit.com/#download"
#define AppID 			"{B4F34ABD-3329-4F24-9B0A-23E58A682418}"
#define ServerPath 		"http://download.noxbit.com/"
#define AppVersionFile 	"version.txt"
#define AppSetupFile 	"noxbit-setup.exe"
#define UPDVersion 		"0.9.0.0"

[Setup]
AppName={#AppName}
AppVerName={#AppName}
AppPublisher={#AppPublisher}
AppPublisherURL={#AppURL}
AppSupportURL={#AppSupportURL}
AppUpdatesURL={#AppUpdatesURL}
AppID={{#AppID}

PrivilegesRequired=none
DefaultDirName={pf}\{#AppName}
DefaultGroupName={#AppName}
OutputBaseFilename=noxbit-update
DisableWelcomePage=true
DisableDirPage=true
DisableProgramGroupPage=true

VersionInfoCopyright={#AppVendor}
VersionInfoProductName={#AppName}
VersionInfoVersion={#UPDVersion}
VersionInfoCompany={#AppVendor}
VersionInfoProductVersion={#UPDVersion}
AppCopyright=Copyright © 2015-2016 NoxBit
SetupLogging=true
Uninstallable=false
ArchitecturesInstallIn64BitMode=x64

[Code]

//
// DESCRIPTION:
// 			Get number of {#AppName} version from server
//
function GetVersion(var Response: String): Boolean;
var
  WinHttpRequest: Variant;
begin
  Result := True;
  try
    WinHttpRequest := CreateOleObject('WinHttp.WinHttpRequest.5.1');
    WinHttpRequest.Open('GET', '{#ServerPath}' + '{#AppVersionFile}', False);
    WinHttpRequest.Send;
    Response := WinHttpRequest.ResponseText;
  except
    Result := False;
    Log(GetExceptionMessage);
  end;
end;


//
// DESCRIPTION:
// 			Parse version string
//
procedure Explode(var Dest: TArrayOfString; Text: String; Separator: String);
var
  i, p: Integer;
begin
	i := 0;
	repeat
		SetArrayLength(Dest, i+1);
		p := Pos(Separator, Text);
		if ( p > 0 ) then
		begin
			Dest[i] := Copy(Text, 1, p-1);
			//Text := Copy(Text, p + Length(Separator), Length(Text));
			Delete(Text, 1, p);
			i := i + 1;
		end
		else
		begin
			Dest[i] := Text;
			Text := '';
		end;
	until Length(Text)=0;
end;


//
// DESCRIPTION:
// 			Check of newer {#AppName} client in the server
//
function InitializeSetup : Boolean;
var
	Text, Response, tmp_dir : String;
	cli, srv : TArrayOfString;
	i, len, status : Integer;
begin
	// Do not allow the update to continue initially
	Result := False;
	ITD_Init();

	// Remove old setup.exe from TEMP dir
	tmp_dir := GetTempDir();
	DeleteFile(tmp_dir + '\' + '{#AppSetupFile}');

	// Get install location of {#AppName} client
	if	( RegValueExists(HKEY_LOCAL_MACHINE,  'Software\{#AppVendor}', 'InstallPath') = False ) then
	begin
		Log('Registry key "HKLM\Software\{#AppVendor}\InstallPath" not found');
		MsgBox('{#AppName} is not installed!', mbError, MB_OK);
		Abort;
	end
	Log('Registry key "HKLM\Software\{#AppVendor}\InstallPath" found');

	Log('Server path: {#ServerPath}');

	// Get current version number from server
	if ( GetVersion(Response) = False ) then
	begin
		Log('Error occurs while checking updates for {#AppName}');
		Abort;
	end;
	Log('Last version: ' + Response);

	// Get current installed version number
	if ( RegQueryStringValue(HKEY_LOCAL_MACHINE,  'Software\{#AppVendor}', 'Version', Text) = False) then
	begin
		Log('Error occurs while checking currently installed version of {#AppName}');
		Log('Key HKLM\Software\{#AppVendor} not found');
		Abort;
	end;
	Log('Currently installed version: ' + Text);

	// Parse Response
	// Respose structure:
	// 			<major>.<minor>.<build>.<release>
	// After parsing we get array of stings:
	//		0	<major>
	//		1	<minor>
	//		2	<build>
	//		3	<release>
	Explode(srv, Response,'.');
	Explode(cli, Text, '.');

	// Compare versions
	len := GetArrayLength(srv);

	// Check ranges
	status := 0;
	for i := 0 to len-1 do
	begin
		if CompareText(srv[i], cli[i]) > 0 then
		begin
			break;
		end;

		if CompareText(cli[i], srv[i]) > 0 then
		begin
			status := 1;
			break;
		end;
	end;

	if (status = 0) and ( i < len ) then
	begin
		status := MsgBox('New version of {#AppName} ('+ srv[0] + '.' + srv[1] + '.' + srv[2] + '.' + srv[3] +') is available!' #13#10 'Do you want to download it now?', mbConfirmation, MB_YESNO);
	end;

	// Download setup file
	if ( status = IDYES ) then
    begin
		if ( ITD_DownloadFile('{#ServerPath}' + '{#AppSetupFile}', tmp_dir + '\' + '{#AppSetupFile}') <> ITDERR_SUCCESS) then
		begin
			Log('Error occurs while downloading new version of {#AppName} setup');
			Abort;
		end;

		Exec(tmp_dir + '\' + '{#AppSetupFile}', '', '', SW_SHOW, ewNoWait, status);
	//	ShellExec('', '{#ServerPath}' + '{#AppSetupFile}', '', '', SW_SHOW, ewNoWait, ErrorCode);
    end
end;

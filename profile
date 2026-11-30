# init runs this once; later shell exits are supervised by stock init.
fn halt { /boot/boot -h }
if(test -f /usr/$user/lib/profile.local) . /usr/$user/lib/profile.local
if(test -e /dev/draw/new){
	. /lib/fontenv
	plumber
	if(~ $uiscale 2)
		exec rio -i 'window -r 40 40 1980 1460 acme-start'
	if not exec rio -i 'window -r 20 20 990 730 acme-start'
}
if not exec rc -i
